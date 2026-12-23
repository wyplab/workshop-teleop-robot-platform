#include "TeleopSafety.h"
#include <cmath>

TeleopSafety::TeleopSafety()
    : limits_()
{
}

TeleopSafety::TeleopSafety(const Limits& limits)
    : limits_(limits)
{
}

float TeleopSafety::Clamp(float v, float lo, float hi)
{
    if(v < lo) return lo;
    if(v > hi) return hi;
    return v;
}

bool TeleopSafety::OnVelocity(uint32_t seq, uint64_t ts, float linear, float angular, int64_t now_ms)
{
    if(!std::isfinite(linear) || !std::isfinite(angular))
    {
        return false;
    }

    std::lock_guard<std::mutex> lock(mutex_);
    if(seq != 0 && seq <= last_vel_seq_)
    {
        return false;
    }

    ExpireLocked(now_ms);  // A late arrival must not hide a missed deadline.
    last_vel_seq_ = seq;
    last_cmd_seq_ = seq;
    last_cmd_ts_ = ts;
    last_cmd_rx_ms_ = now_ms;
    ++rx_cmd_count_;

    if(estop_latched_)
    {
        // 急停锁存期间拒绝执行运动指令，但仍记录 last_seq 供控制端观测 RTT
        cmd_linear_ = 0.0f;
        cmd_angular_ = 0.0f;
        return true;
    }

    velocity_rx_ms_ = now_ms;
    velocity_armed_ = true;
    cmd_linear_ = Clamp(linear, -limits_.max_linear, limits_.max_linear);
    cmd_angular_ = Clamp(angular, -limits_.max_angular, limits_.max_angular);
    return true;
}

bool TeleopSafety::OnGimbal(uint32_t seq, uint64_t ts, float pan_rate, float tilt_rate, int64_t now_ms)
{
    if(!std::isfinite(pan_rate) || !std::isfinite(tilt_rate))
    {
        return false;
    }

    std::lock_guard<std::mutex> lock(mutex_);
    if(seq != 0 && seq <= last_gimbal_seq_)
    {
        return false;
    }

    ExpireLocked(now_ms);  // A late arrival must not hide a missed deadline.
    last_gimbal_seq_ = seq;
    last_cmd_seq_ = seq;
    last_cmd_ts_ = ts;
    last_cmd_rx_ms_ = now_ms;
    ++rx_cmd_count_;

    if(estop_latched_)
    {
        // 急停锁存期间云台锁定
        cmd_pan_rate_ = 0.0f;
        cmd_tilt_rate_ = 0.0f;
        return true;
    }

    gimbal_rx_ms_ = now_ms;
    gimbal_armed_ = true;
    cmd_pan_rate_ = Clamp(pan_rate, -limits_.max_pan_rate, limits_.max_pan_rate);
    cmd_tilt_rate_ = Clamp(tilt_rate, -limits_.max_tilt_rate, limits_.max_tilt_rate);
    return true;
}

void TeleopSafety::OnEstop(uint8_t state, uint8_t reason, int64_t now_ms)
{
    (void)now_ms;
    std::lock_guard<std::mutex> lock(mutex_);

    if(state == ESTOP_TRIGGERED)
    {
        estop_latched_ = true;
        estop_reason_ = (reason != ESTOP_NONE) ? reason : static_cast<uint8_t>(ESTOP_OPERATOR);
        velocity_armed_ = gimbal_armed_ = false;
        cmd_linear_ = 0.0f;
        cmd_angular_ = 0.0f;
        cmd_pan_rate_ = 0.0f;
        cmd_tilt_rate_ = 0.0f;
        // 急停复位序号基线，避免控制端重连或接管后被旧序号拦住
        last_vel_seq_ = 0;
        last_gimbal_seq_ = 0;
    }
    else if(state == ESTOP_RELEASED)
    {
        estop_latched_ = false;
        estop_reason_ = ESTOP_NONE;
        velocity_armed_ = gimbal_armed_ = false;
        cmd_linear_ = 0.0f;
        cmd_angular_ = 0.0f;
        cmd_pan_rate_ = 0.0f;
        cmd_tilt_rate_ = 0.0f;
        last_vel_seq_ = 0;
        last_gimbal_seq_ = 0;
    }
}

bool TeleopSafety::CheckWatchdog(int64_t now_ms)
{
    std::lock_guard<std::mutex> lock(mutex_);
    return ExpireLocked(now_ms);
}

bool TeleopSafety::ExpireLocked(int64_t now_ms)
{
    if(estop_latched_)
    {
        return false;
    }

    const bool stale_velocity = velocity_armed_ && now_ms - velocity_rx_ms_ > limits_.cmd_timeout_ms;
    const bool stale_gimbal = gimbal_armed_ && now_ms - gimbal_rx_ms_ > limits_.cmd_timeout_ms;
    if(stale_velocity || stale_gimbal)
    {
        estop_latched_ = true;
        estop_reason_ = ESTOP_TIMEOUT;
        velocity_armed_ = gimbal_armed_ = false;
        cmd_linear_ = 0.0f;
        cmd_angular_ = 0.0f;
        cmd_pan_rate_ = 0.0f;
        cmd_tilt_rate_ = 0.0f;
        last_vel_seq_ = 0;
        last_gimbal_seq_ = 0;
        return true;
    }
    return false;
}

void TeleopSafety::StopAndLatch(uint8_t reason)
{
    OnEstop(ESTOP_TRIGGERED, reason, 0);
}

TeleopSafety::Output TeleopSafety::GetOutput() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    Output out;
    out.linear = estop_latched_ ? 0.0f : cmd_linear_;
    out.angular = estop_latched_ ? 0.0f : cmd_angular_;
    out.pan_rate = estop_latched_ ? 0.0f : cmd_pan_rate_;
    out.tilt_rate = estop_latched_ ? 0.0f : cmd_tilt_rate_;
    out.estop = estop_latched_;
    out.reason = estop_reason_;
    out.last_seq = last_cmd_seq_;
    out.last_cmd_ts = last_cmd_ts_;
    out.last_cmd_rx_ms = last_cmd_rx_ms_;
    return out;
}

uint32_t TeleopSafety::TakeRxCmdCount()
{
    std::lock_guard<std::mutex> lock(mutex_);
    uint32_t c = rx_cmd_count_;
    rx_cmd_count_ = 0;
    return c;
}
