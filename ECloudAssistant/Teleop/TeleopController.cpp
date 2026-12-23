#include "TeleopController.h"
#include "SigConnection.h"
#include "../common/teleop_protocol.h"
#include <Qt>
#include <QDebug>
#include <windows.h>
#include <mmsystem.h>
#include <chrono>
#include <cmath>

TeleopController::TeleopController(std::weak_ptr<SigConnection> conn)
    : sig_conn_(std::move(conn))
{
}

TeleopController::~TeleopController()
{
    Stop();
}

void TeleopController::Start()
{
    bool expected = false;
    if (!running_.compare_exchange_strong(expected, true))
    {
        return;
    }
    thread_.reset(new std::thread(&TeleopController::RunLoop, this));
}

void TeleopController::Stop()
{
    bool expected = true;
    if (!running_.compare_exchange_strong(expected, false))
    {
        return;
    }
    if (thread_ && thread_->joinable())
    {
        thread_->join();
    }
    thread_.reset();
}

bool TeleopController::HandleKey(int qtKey, bool pressed)
{
    std::lock_guard<std::mutex> lock(input_mutex_);
    switch (qtKey)
    {
    case Qt::Key_W:     key_w_ = pressed;     return true;
    case Qt::Key_S:     key_s_ = pressed;     return true;
    case Qt::Key_A:     key_a_ = pressed;     return true;
    case Qt::Key_D:     key_d_ = pressed;     return true;
    case Qt::Key_Left:  key_left_ = pressed;  return true;
    case Qt::Key_Right: key_right_ = pressed; return true;
    case Qt::Key_Up:    key_up_ = pressed;    return true;
    case Qt::Key_Down:  key_down_ = pressed;  return true;
    default:
        return false;
    }
}

void TeleopController::ClearAllKeys()
{
    std::lock_guard<std::mutex> lock(input_mutex_);
    key_w_ = key_s_ = key_a_ = key_d_ = false;
    key_left_ = key_right_ = key_up_ = key_down_ = false;
}

void TeleopController::TriggerEstop(uint8_t reason)
{
    ClearAllKeys();
    ClearOverride();
    auto conn = sig_conn_.lock();
    if (conn && !conn->IsClosed())
    {
        qDebug() << "[Teleop] 发送 ESTOP_TRIGGERED reason=" << static_cast<int>(reason);
        conn->SendEstop(ESTOP_TRIGGERED, reason);
    }
}

void TeleopController::ReleaseEstop()
{
    auto conn = sig_conn_.lock();
    if (conn && !conn->IsClosed())
    {
        qDebug() << "[Teleop] 发送 ESTOP_RELEASED (OPERATOR)";
        conn->SendEstop(ESTOP_RELEASED, ESTOP_OPERATOR);
    }
}

void TeleopController::SetGimbalLocked(bool locked)
{
    gimbal_locked_.store(locked);
    qDebug() << "[Teleop] 云台锁定状态 ->" << (locked ? "LOCKED" : "UNLOCKED");
}

void TeleopController::InjectGamepadState(const GamepadInput::State& st)
{
    gamepad_.InjectState(st);
}

void TeleopController::ClearInjectedGamepad()
{
    gamepad_.ClearInjectedState();
}

void TeleopController::SetPaused(bool paused)
{
    paused_.store(paused);
    qDebug() << "[Teleop] 50Hz 指令流" << (paused ? "已暂停（看门狗测试）" : "已恢复");
}

void TeleopController::SetOverride(float linear, float angular, float panRate, float tiltRate)
{
    std::lock_guard<std::mutex> lock(input_mutex_);
    override_active_ = true;
    ov_linear_ = linear;
    ov_angular_ = angular;
    ov_pan_ = panRate;
    ov_tilt_ = tiltRate;
}

void TeleopController::ClearOverride()
{
    std::lock_guard<std::mutex> lock(input_mutex_);
    override_active_ = false;
    ov_linear_ = ov_angular_ = ov_pan_ = ov_tilt_ = 0.0f;
}

TeleopController::Stats TeleopController::GetStats() const
{
    std::lock_guard<std::mutex> lock(stats_mutex_);
    Stats s = stats_;
    s.paused = paused_.load();
    s.gimbal_locked = gimbal_locked_.load();
    return s;
}

void TeleopController::ComputeTargetsLocked(const GamepadInput::State& gp,
                                            float& linear, float& angular,
                                            float& panRate, float& tiltRate) const
{
    if (override_active_)
    {
        linear = ov_linear_;
        angular = ov_angular_;
        panRate = gimbal_locked_.load() ? 0.0f : ov_pan_;
        tiltRate = gimbal_locked_.load() ? 0.0f : ov_tilt_;
        return;
    }

    linear = (key_w_ ? kLinearSpeed : 0.0f) - (key_s_ ? kLinearSpeed : 0.0f);
    angular = (key_a_ ? kAngularSpeed : 0.0f) - (key_d_ ? kAngularSpeed : 0.0f);
    panRate = (key_left_ ? kPanRateDeg : 0.0f) - (key_right_ ? kPanRateDeg : 0.0f);
    tiltRate = (key_up_ ? kTiltRateDeg : 0.0f) - (key_down_ ? kTiltRateDeg : 0.0f);

    if (gp.connected)
    {
        const float scale = gp.btn_slow ? 0.5f : 1.0f;
        if (linear == 0.0f && gp.left_y != 0.0f)
        {
            linear = gp.left_y * kLinearSpeed * scale;
        }
        if (angular == 0.0f && gp.left_x != 0.0f)
        {
            // 左推为正（逆时针左转），右推为负
            angular = -gp.left_x * kAngularSpeed * scale;
        }
        if (panRate == 0.0f && gp.right_x != 0.0f)
        {
            panRate = -gp.right_x * kPanRateDeg * scale;
        }
        if (tiltRate == 0.0f && gp.right_y != 0.0f)
        {
            tiltRate = gp.right_y * kTiltRateDeg * scale;
        }
    }

    if (gimbal_locked_.load())
    {
        panRate = 0.0f;
        tiltRate = 0.0f;
    }
}

void TeleopController::RunLoop()
{
    // Windows 默认系统时钟分辨率 15.6ms，不调高会造成 20ms 周期严重抖动
    timeBeginPeriod(1);

    using Clock = std::chrono::steady_clock;
    const auto period = std::chrono::milliseconds(kPeriodMs);
    auto nextTick = Clock::now();
    auto lastSend = nextTick;
    auto windowStart = nextTick;

    uint32_t windowTicks = 0;
    double windowPeriodSumMs = 0.0;
    double windowMaxJitterMs = 0.0;
    uint64_t totalPackets = 0;
    bool hasLastSend = false;

    bool prevGpEstop = false;
    bool prevGpRelease = false;
    bool prevGpLock = false;

    while (running_.load())
    {
        nextTick += period;

        GamepadInput::State gp;
        if (gamepad_enabled_.load())
        {
            gamepad_.Poll(gp);
        }

        // 手柄按键上升沿触发急停 / 解除 / 云台锁定切换
        if (gp.connected)
        {
            if (gp.btn_estop && !prevGpEstop)
            {
                qDebug() << "[Gamepad] B 键触发急停";
                TriggerEstop(ESTOP_OPERATOR);
            }
            if (gp.btn_release && !prevGpRelease)
            {
                qDebug() << "[Gamepad] Start 键解除急停";
                ReleaseEstop();
            }
            if (gp.btn_gimbal_lock && !prevGpLock)
            {
                SetGimbalLocked(!gimbal_locked_.load());
            }
            prevGpEstop = gp.btn_estop;
            prevGpRelease = gp.btn_release;
            prevGpLock = gp.btn_gimbal_lock;
        }
        else
        {
            prevGpEstop = prevGpRelease = prevGpLock = false;
        }

        float linear = 0.0f;
        float angular = 0.0f;
        float panRate = 0.0f;
        float tiltRate = 0.0f;
        {
            std::lock_guard<std::mutex> lock(input_mutex_);
            ComputeTargetsLocked(gp, linear, angular, panRate, tiltRate);
        }

        auto now = Clock::now();
        bool sent = false;
        if (!paused_.load())
        {
            auto conn = sig_conn_.lock();
            if (conn && !conn->IsClosed() && conn->isPuller())
            {
                // 每拍同时发速度与云台角速度（含零速），保证双看门狗持续喂狗
                conn->SendVelocity(linear, angular);
                conn->SendGimbal(panRate, tiltRate);
                totalPackets += 2;
                sent = true;
            }
        }

        if (sent)
        {
            if (hasLastSend)
            {
                double dtMs = std::chrono::duration<double, std::milli>(now - lastSend).count();
                windowPeriodSumMs += dtMs;
                double jitter = std::fabs(dtMs - static_cast<double>(kPeriodMs));
                if (jitter > windowMaxJitterMs)
                {
                    windowMaxJitterMs = jitter;
                }
                ++windowTicks;
            }
            lastSend = now;
            hasLastSend = true;
        }
        else
        {
            hasLastSend = false;
        }

        double winMs = std::chrono::duration<double, std::milli>(now - windowStart).count();
        if (winMs >= 500.0)
        {
            std::lock_guard<std::mutex> lock(stats_mutex_);
            stats_.tx_hz = (windowTicks > 0 && winMs > 0.0)
                               ? (static_cast<double>(windowTicks) * 1000.0 / winMs)
                               : 0.0;
            stats_.avg_period_ms = (windowTicks > 0)
                                       ? (windowPeriodSumMs / static_cast<double>(windowTicks))
                                       : 0.0;
            stats_.max_jitter_ms = windowMaxJitterMs;
            stats_.tx_packets = totalPackets;
            stats_.cmd_linear = linear;
            stats_.cmd_angular = angular;
            stats_.cmd_pan_rate = panRate;
            stats_.cmd_tilt_rate = tiltRate;
            stats_.paused = paused_.load();
            stats_.gamepad_connected = gp.connected;
            stats_.gimbal_locked = gimbal_locked_.load();

            windowStart = now;
            windowTicks = 0;
            windowPeriodSumMs = 0.0;
            windowMaxJitterMs = 0.0;
        }

        auto after = Clock::now();
        if (nextTick > after)
        {
            std::this_thread::sleep_until(nextTick);
        }
        else if ((after - nextTick) > std::chrono::milliseconds(100))
        {
            // 防止系统休眠或卡顿后疯狂补发
            nextTick = after;
        }
    }

    timeEndPeriod(1);
}
