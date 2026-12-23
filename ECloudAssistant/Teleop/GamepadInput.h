#ifndef GAMEPADINPUT_H
#define GAMEPADINPUT_H

#include <cstdint>
#include <mutex>

// Windows XInput 手柄采集模块：
// - 动态加载 xinput1_4.dll / xinput9_1_0.dll，无硬件或 SDK 依赖时安全降级
// - 对左右摇杆做死区归一化（默认 0.15）与非线性平滑
// - 提供虚拟状态注入接口（InjectState），供无物理手柄环境下的端到端自动化验证
class GamepadInput
{
public:
    struct State
    {
        bool  connected = false;
        float left_x = 0.0f;       // [-1, 1] 右正左负
        float left_y = 0.0f;       // [-1, 1] 上正下负
        float right_x = 0.0f;      // [-1, 1] 右正左负
        float right_y = 0.0f;      // [-1, 1] 上正下负
        float left_trigger = 0.0f; // [0, 1]
        float right_trigger = 0.0f;// [0, 1]
        bool  btn_estop = false;      // B 键：触发急停
        bool  btn_release = false;    // Start 键：解除急停
        bool  btn_gimbal_lock = false;// LB 键：切换云台锁定
        bool  btn_slow = false;       // RB 键：精细低速模式（0.5x）
        bool  injected = false;       // 是否由测试钩子虚拟注入
    };

    explicit GamepadInput(float deadzone = 0.15f);
    ~GamepadInput();

    GamepadInput(const GamepadInput&) = delete;
    GamepadInput& operator=(const GamepadInput&) = delete;

    // 轮询 0 号手柄状态；若已启用虚拟注入则返回注入状态
    bool Poll(State& outState);

    // 虚拟状态注入（用于自动化测试或硬件缺失时的验证）
    void InjectState(const State& st);
    void ClearInjectedState();

    static float NormalizeAxis(int16_t raw, float deadzone = 0.15f);

private:
    bool EnsureLoaded();

    float deadzone_ = 0.15f;
    void* dll_handle_ = nullptr;
    void* get_state_fn_ = nullptr;
    bool  load_attempted_ = false;

    mutable std::mutex inject_mutex_;
    bool  inject_active_ = false;
    State injected_state_;
};

#endif // GAMEPADINPUT_H
