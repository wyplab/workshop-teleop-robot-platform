#ifndef TELEOPCONTROLLER_H
#define TELEOPCONTROLLER_H

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>
#include "GamepadInput.h"

class SigConnection;

// 控制端定频遥操作发送器：
// - 独立线程 50Hz（20ms）绝对截止时间循环，不依赖 Windows 15.6ms 默认时钟或 select 定时器
// - 每拍固定下发 VELOCITY + GIMBAL（包含零速），用于持续喂服务端/机器人双看门狗
// - 同时支持键盘 WASD/方向键 与 XInput 手柄摇杆/按键映射，支持云台锁与视频断流急停
// - 持有 weak_ptr<SigConnection>，Stop() 必须在连接释放前 join
class TeleopController
{
public:
    struct Stats
    {
        double   tx_hz = 0.0;
        double   avg_period_ms = 0.0;
        double   max_jitter_ms = 0.0;
        uint64_t tx_packets = 0;
        float    cmd_linear = 0.0f;
        float    cmd_angular = 0.0f;
        float    cmd_pan_rate = 0.0f;
        float    cmd_tilt_rate = 0.0f;
        bool     paused = false;
        bool     gamepad_connected = false;
        bool     gimbal_locked = false;
    };

    explicit TeleopController(std::weak_ptr<SigConnection> conn);
    ~TeleopController();

    void Start();
    void Stop();

    // 由 Qt 主线程在 keyPressEvent / keyReleaseEvent 调用
    // 返回 true 表示该按键已被遥操作消费，不再作为桌面键鼠事件发送
    bool HandleKey(int qtKey, bool pressed);
    void ClearAllKeys();

    // 急停触发与显式解除：不走周期队列，立即发送（reason 默认 ESTOP_OPERATOR=1，视频断流传 ESTOP_VIDEO_LOST=4）
    void TriggerEstop(uint8_t reason = 1);
    void ReleaseEstop();

    // 云台锁（锁定时强制 pan/tilt 速度归零）
    void SetGimbalLocked(bool locked);
    bool IsGimbalLocked() const { return gimbal_locked_.load(); }

    // 多画面模式下仅激活窗口启用物理手柄采集
    void SetGamepadEnabled(bool enabled) { gamepad_enabled_.store(enabled); }
    void InjectGamepadState(const GamepadInput::State& st);
    void ClearInjectedGamepad();

    // 停发开关（F9 或自动化测试用）：保持 TCP 连接存活但停止发运动指令，用于验证看门狗
    void SetPaused(bool paused);
    bool IsPaused() const { return paused_.load(); }

    // 自动化测试覆盖目标速度（优先级高于键盘与手柄）
    void SetOverride(float linear, float angular, float panRate, float tiltRate);
    void ClearOverride();

    Stats GetStats() const;

private:
    void RunLoop();
    void ComputeTargetsLocked(const GamepadInput::State& gp,
                              float& linear, float& angular,
                              float& panRate, float& tiltRate) const;

    static constexpr int   kPeriodMs        = 20;     // 50 Hz
    static constexpr float kLinearSpeed     = 0.8f;   // m/s
    static constexpr float kAngularSpeed    = 1.0f;   // rad/s
    static constexpr float kPanRateDeg      = 35.0f;  // deg/s
    static constexpr float kTiltRateDeg     = 25.0f;  // deg/s

    std::weak_ptr<SigConnection> sig_conn_;
    std::atomic<bool> running_{false};
    std::atomic<bool> paused_{false};
    std::atomic<bool> gimbal_locked_{false};
    std::atomic<bool> gamepad_enabled_{true};
    std::unique_ptr<std::thread> thread_;
    GamepadInput gamepad_;

    mutable std::mutex input_mutex_;
    bool key_w_ = false;
    bool key_s_ = false;
    bool key_a_ = false;
    bool key_d_ = false;
    bool key_left_ = false;
    bool key_right_ = false;
    bool key_up_ = false;
    bool key_down_ = false;

    bool  override_active_ = false;
    float ov_linear_ = 0.0f;
    float ov_angular_ = 0.0f;
    float ov_pan_ = 0.0f;
    float ov_tilt_ = 0.0f;

    mutable std::mutex stats_mutex_;
    Stats stats_;
};

#endif // TELEOPCONTROLLER_H
