#include "GamepadInput.h"
#include <windows.h>
#include <cmath>
#include <cstring>

namespace
{
    // 与 Win32 <xinput.h> 二进制布局完全一致，无需链接 xinput.lib
    struct XInputGamepadRaw
    {
        WORD  wButtons;
        BYTE  bLeftTrigger;
        BYTE  bRightTrigger;
        SHORT sThumbLX;
        SHORT sThumbLY;
        SHORT sThumbRX;
        SHORT sThumbRY;
    };

    struct XInputStateRaw
    {
        DWORD            dwPacketNumber;
        XInputGamepadRaw Gamepad;
    };

    using FnXInputGetState = DWORD (WINAPI *)(DWORD dwUserIndex, XInputStateRaw* pState);

    constexpr WORD kBtnStart = 0x0010;
    constexpr WORD kBtnLB    = 0x0100;
    constexpr WORD kBtnRB    = 0x0200;
    constexpr WORD kBtnB     = 0x2000;
}

GamepadInput::GamepadInput(float deadzone)
    : deadzone_(deadzone)
{
}

GamepadInput::~GamepadInput()
{
    if (dll_handle_)
    {
        FreeLibrary(static_cast<HMODULE>(dll_handle_));
        dll_handle_ = nullptr;
        get_state_fn_ = nullptr;
    }
}

bool GamepadInput::EnsureLoaded()
{
    if (load_attempted_)
    {
        return get_state_fn_ != nullptr;
    }
    load_attempted_ = true;

    const wchar_t* candidates[] = { L"xinput1_4.dll", L"xinput9_1_0.dll", L"xinput1_3.dll" };
    for (const wchar_t* name : candidates)
    {
        HMODULE mod = LoadLibraryW(name);
        if (mod)
        {
            FARPROC proc = GetProcAddress(mod, "XInputGetState");
            if (proc)
            {
                dll_handle_ = mod;
                get_state_fn_ = reinterpret_cast<void*>(proc);
                return true;
            }
            FreeLibrary(mod);
        }
    }
    return false;
}

float GamepadInput::NormalizeAxis(int16_t raw, float deadzone)
{
    float v = (raw < 0) ? (static_cast<float>(raw) / 32768.0f)
                        : (static_cast<float>(raw) / 32767.0f);
    if (v > 1.0f) v = 1.0f;
    if (v < -1.0f) v = -1.0f;

    const float mag = std::fabs(v);
    if (mag <= deadzone)
    {
        return 0.0f;
    }
    float scaled = (mag - deadzone) / (1.0f - deadzone);
    if (scaled > 1.0f) scaled = 1.0f;
    return (v >= 0.0f) ? scaled : -scaled;
}

void GamepadInput::InjectState(const State& st)
{
    std::lock_guard<std::mutex> lock(inject_mutex_);
    inject_active_ = true;
    injected_state_ = st;
    injected_state_.connected = true;
    injected_state_.injected = true;
}

void GamepadInput::ClearInjectedState()
{
    std::lock_guard<std::mutex> lock(inject_mutex_);
    inject_active_ = false;
    injected_state_ = State{};
}

bool GamepadInput::Poll(State& outState)
{
    outState = State{};

    {
        std::lock_guard<std::mutex> lock(inject_mutex_);
        if (inject_active_)
        {
            outState = injected_state_;
            return true;
        }
    }

    if (!EnsureLoaded())
    {
        return false;
    }

    auto fn = reinterpret_cast<FnXInputGetState>(get_state_fn_);
    XInputStateRaw raw;
    std::memset(&raw, 0, sizeof(raw));
    if (fn(0, &raw) != ERROR_SUCCESS)
    {
        return false;
    }

    outState.connected = true;
    outState.left_x = NormalizeAxis(raw.Gamepad.sThumbLX, deadzone_);
    outState.left_y = NormalizeAxis(raw.Gamepad.sThumbLY, deadzone_);
    outState.right_x = NormalizeAxis(raw.Gamepad.sThumbRX, deadzone_);
    outState.right_y = NormalizeAxis(raw.Gamepad.sThumbRY, deadzone_);
    outState.left_trigger = static_cast<float>(raw.Gamepad.bLeftTrigger) / 255.0f;
    outState.right_trigger = static_cast<float>(raw.Gamepad.bRightTrigger) / 255.0f;
    outState.btn_estop = (raw.Gamepad.wButtons & kBtnB) != 0;
    outState.btn_release = (raw.Gamepad.wButtons & kBtnStart) != 0;
    outState.btn_gimbal_lock = (raw.Gamepad.wButtons & kBtnLB) != 0;
    outState.btn_slow = (raw.Gamepad.wButtons & kBtnRB) != 0;
    return true;
}
