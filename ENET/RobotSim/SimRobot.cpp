#include "SimRobot.h"
#include <algorithm>
#include <cmath>

namespace
{
constexpr float kApproachSpeed = 0.5f;
constexpr float kStopTolerance = 0.005f;
constexpr float kPi = 3.14159265f;
}

SimRobot::SimRobot(std::shared_ptr<const WorkshopWorld> world, const std::string& device)
    : world_(std::move(world))
{
    if (world_) {
        auto spawn = world_->GetSpawnPose(device);
        state_.x = spawn.x;
        state_.y = spawn.y;
        state_.yaw = spawn.yaw;
        state_.obstacle_clearance = world_->MeasureForwardClearance(state_.x, state_.y, state_.yaw);
    }
}

float SimRobot::MoveToward(float current, float target, float max_delta)
{
    float diff = target - current;
    if(diff > max_delta) return current + max_delta;
    if(diff < -max_delta) return current - max_delta;
    return target;
}

float SimRobot::Clamp(float v, float lo, float hi)
{
    if(v < lo) return lo;
    if(v > hi) return hi;
    return v;
}

void SimRobot::Step(float dt_sec,
                    float target_linear,
                    float target_angular,
                    float pan_rate_deg,
                    float tilt_rate_deg,
                    bool estop,
                    uint8_t estop_reason)
{
    if(dt_sec <= 0.0f || dt_sec > 0.5f)
    {
        return;
    }

    std::lock_guard<std::mutex> lock(mutex_);
    state_.obstacle_limited = false;
    state_.obstacle_stopped = false;
    ++state_.step;
    state_.estop = estop;
    state_.estop_reason = estop_reason;

    if(estop)
    {
        // 急停：立即制动归零 + 云台角度锁定不动
        state_.linear = 0.0f;
        state_.angular = 0.0f;
        return;
    }

    const float maxSpeedChange = kMaxLinAccel * dt_sec;
    const float previousSpeed = state_.linear;
    const float requestedSpeed = MoveToward(previousSpeed, target_linear, maxSpeedChange);
    state_.reversing = requestedSpeed < 0.0f || (requestedSpeed == 0.0f && target_linear < 0.0f);
    state_.angular = MoveToward(state_.angular, target_angular, kMaxAngAccel * dt_sec);

    state_.yaw += state_.angular * dt_sec;
    const float dx = std::cos(state_.yaw), dy = std::sin(state_.yaw);
    const float driveYaw = state_.yaw + (state_.reversing ? kPi : 0.0f);
    state_.linear = requestedSpeed;
    if (world_) {
        const float clearance = world_->MeasureForwardClearance(state_.x, state_.y, driveYaw);
        const float travel = std::max(0.0f, clearance - kObstacleStopDistance);
        if (clearance <= kObstacleSlowDistance) {
            const float limit = travel <= kStopTolerance ? 0.0f :
                kApproachSpeed * travel / (kObstacleSlowDistance - kObstacleStopDistance);
            const float desiredSpeed = Clamp(target_linear, -limit, limit);
            state_.obstacle_limited = desiredSpeed != target_linear || std::abs(requestedSpeed) > limit;
            state_.obstacle_stopped = state_.obstacle_limited && limit == 0.0f;
            state_.linear = limit == 0.0f ? 0.0f : MoveToward(previousSpeed, desiredSpeed, maxSpeedChange);
        }
        // Keep the simulated footprint outside the stop margin even on a long control tick.
        state_.linear = Clamp(state_.linear, -travel / dt_sec, travel / dt_sec);
    }
    const float step = state_.linear * dt_sec;
    float x = state_.x + dx * step, y = state_.y + dy * step;
    if (world_) {
        bool collided = false;
        world_->ResolveMovement(state_.x, state_.y, x, y, WorkshopWorld::kRobotRadius, x, y, collided);
        if (collided) state_.linear = ((x-state_.x)*dx + (y-state_.y)*dy) / dt_sec;
    }
    state_.odometer += (x-state_.x)*dx + (y-state_.y)*dy;
    state_.x = x;
    state_.y = y;
    if (world_) {
        state_.obstacle_clearance = world_->MeasureForwardClearance(x, y, driveYaw);
    }

    state_.pan_deg = Clamp(state_.pan_deg + pan_rate_deg * dt_sec, -kPanLimitDeg, kPanLimitDeg);
    state_.tilt_deg = Clamp(state_.tilt_deg + tilt_rate_deg * dt_sec, -kTiltLimitDeg, kTiltLimitDeg);
}

SimRobot::Snapshot SimRobot::GetSnapshot() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return state_;
}
