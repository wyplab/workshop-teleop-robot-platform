#ifndef _SIM_ROBOT_H_
#define _SIM_ROBOT_H_

#include <cstdint>
#include <mutex>
#include <memory>
#include "WorkshopWorld.h"

// 模拟差速底盘 + 双轴云台运动学模型
class SimRobot
{
public:
    static constexpr float kObstacleSlowDistance = 1.0f;
    static constexpr float kObstacleStopDistance = 0.15f;

    struct Snapshot
    {
        uint64_t step = 0; // Monotonic simulation sample ID
        float x = 0.0f;          // 世界坐标 X (m)
        float y = 0.0f;          // 世界坐标 Y (m)
        float yaw = 0.0f;        // 航向角 (rad)
        float odometer = 0.0f;   // 沿车体朝向累计有符号里程 (m，前进增、后退减)
        float linear = 0.0f;     // 实际线速度 (m/s)
        float angular = 0.0f;    // 实际角速度 (rad/s)
        float pan_deg = 0.0f;    // 云台水平角 (deg, [-120, 120])
        float tilt_deg = 0.0f;   // 云台俯仰角 (deg, [-45, 45])
        bool  reversing = false;  // 由行驶指令决定，碰撞停车时保留倒车方向
        float obstacle_clearance = kObstacleSlowDistance + 1.0f;
        bool  obstacle_limited = false;
        bool  obstacle_stopped = false;
        bool  estop = false;
        uint8_t estop_reason = 0;
    };

    SimRobot(std::shared_ptr<const WorkshopWorld> world = {}, const std::string& device = {});

    void Step(float dt_sec,
              float target_linear,
              float target_angular,
              float pan_rate_deg,
              float tilt_rate_deg,
              bool estop,
              uint8_t estop_reason);

    Snapshot GetSnapshot() const;

private:
    static float MoveToward(float current, float target, float max_delta);
    static float Clamp(float v, float lo, float hi);

    mutable std::mutex mutex_;
    Snapshot state_;
    std::shared_ptr<const WorkshopWorld> world_;

    static constexpr float kMaxLinAccel = 3.5f;   // m/s^2
    static constexpr float kMaxAngAccel = 6.0f;   // rad/s^2
    static constexpr float kPanLimitDeg = 120.0f;
    static constexpr float kTiltLimitDeg = 45.0f;
};

#endif
