#ifndef _ROBOT_TELEOP_SAFETY_H_
#define _ROBOT_TELEOP_SAFETY_H_

#include <cstdint>
#include <mutex>
#include "../SigServer/define.h"

// 机器人端本地安全层（纵深防御的最后一道防线）：
// 1. 校验 NaN/Inf 与按类型序号单调递增（丢弃乱序旧包）
// 2. 速度与云台角速度限幅
// 3. 急停锁存：触发后立即清零并锁定云台，必须显式收到 ESTOP_RELEASED 才能解除
// 4. 本地看门狗：各通道首次接收后独立计时，任一通道超时，自动锁存急停并清零
class TeleopSafety
{
public:
    struct Limits
    {
        float max_linear     = 1.5f;   // m/s
        float max_angular    = 2.0f;   // rad/s
        float max_pan_rate   = 60.0f;  // deg/s
        float max_tilt_rate  = 45.0f;  // deg/s
        int64_t cmd_timeout_ms = 500;  // 机器人本地看门狗超时（短于服务端 1000ms）
    };

    struct Output
    {
        float linear       = 0.0f;
        float angular      = 0.0f;
        float pan_rate     = 0.0f;
        float tilt_rate    = 0.0f;
        bool  estop        = false;
        uint8_t reason     = ESTOP_NONE;
        uint32_t last_seq  = 0;
        uint64_t last_cmd_ts = 0;
        int64_t  last_cmd_rx_ms = 0;
    };

    TeleopSafety();
    explicit TeleopSafety(const Limits& limits);

    bool OnVelocity(uint32_t seq, uint64_t ts, float linear, float angular, int64_t now_ms);
    bool OnGimbal(uint32_t seq, uint64_t ts, float pan_rate, float tilt_rate, int64_t now_ms);
    void OnEstop(uint8_t state, uint8_t reason, int64_t now_ms);

    // 周期调用（如 50Hz）：若本轮新触发看门狗超时返回 true
    bool CheckWatchdog(int64_t now_ms);

    // 拉流端全部退出 / 断开时复位运动目标
    void StopAndLatch(uint8_t reason);

    Output GetOutput() const;
    uint32_t TakeRxCmdCount();

private:
    static float Clamp(float v, float lo, float hi);

    // Requires mutex_. Called both at periodic ticks and before refreshing a channel.
    bool ExpireLocked(int64_t now_ms);

    Limits limits_;
    mutable std::mutex mutex_;

    bool velocity_armed_ = false;
    bool gimbal_armed_ = false;
    int64_t velocity_rx_ms_ = 0;
    int64_t gimbal_rx_ms_ = 0;
    bool estop_latched_ = false;
    uint8_t estop_reason_ = ESTOP_NONE;

    uint32_t last_vel_seq_ = 0;
    uint32_t last_gimbal_seq_ = 0;
    uint32_t last_cmd_seq_ = 0;
    uint64_t last_cmd_ts_ = 0;
    int64_t  last_cmd_rx_ms_ = 0;

    float cmd_linear_ = 0.0f;
    float cmd_angular_ = 0.0f;
    float cmd_pan_rate_ = 0.0f;
    float cmd_tilt_rate_ = 0.0f;

    uint32_t rx_cmd_count_ = 0;
};

#endif
