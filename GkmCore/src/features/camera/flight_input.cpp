/**
 * @file flight_input.cpp
 * @brief Shared hardware input polling (Keyboard, XInput) and UI/key suppression for free camera modes.
 *
 * Key Mechanisms:
 * - Dynamic XInput Loading: Resolves `xinput1_4.dll` -> `xinput1_3.dll` -> `xinput9_1_0.dll` at runtime without static
 * linking.
 * - UI Key Suppression: Intercepts `InputKeyHandler`, `StandaloneInputModule`, and `Selectable.OnMove` during free
 * camera flight (Photography or Live Drone) to suppress native hotkeys, focus navigation, and slider modifications.
 * - Unified Input Synthesis: Combines analog gamepad axes (with deadzone filtering) and digital keys into one
 * `FlightInput`.
 */

#include "features/camera/flight_input.hpp"
#include "core/hook_registry.hpp"
#include "core/util/log.hpp"
#include "il2cpp/types.hpp"

#include <windows.h>
#include <xinput.h>
#include <algorithm>
#include <cmath>

namespace CameraInput {
namespace {

// ==================== Constants & Types ====================
constexpr bool kLog = true;

using XInputGetState_t = DWORD(WINAPI*)(DWORD dwUserIndex, XINPUT_STATE* pState);

// ==================== IL2CPP Metadata Reflection ====================
il2cpp::AutoClass _clsInputKeyHandler{"InputKeyHandler", "Campus.Common", "Assembly-CSharp"};
il2cpp::AutoClass _clsSlider{"Slider", "UnityEngine.UI", "UnityEngine.UI"};
il2cpp::AutoClass _clsSelectable{"Selectable", "UnityEngine.UI", "UnityEngine.UI"};
il2cpp::AutoClass _clsStandaloneInputModule{"StandaloneInputModule", "UnityEngine.EventSystems", "UnityEngine.UI"};

// ==================== Internal State ====================
bool modeActive[2]{false, false};

XInputGetState_t xinputGetState = nullptr;
bool xinputInitialized = false;

bool keyF8WasDown = false;
bool keyNWasDown = false;
bool padR3WasDown = false;

// ==================== Hook Declarations & Orig ====================
void InputKeyHandler_ApplyKey_Hook(void* self, int32_t keyCode, const MethodInfo* method);
decltype(&InputKeyHandler_ApplyKey_Hook) InputKeyHandler_ApplyKey_Orig = nullptr;

void Slider_OnMove_Hook(void* self, void* eventData, const MethodInfo* method);
decltype(&Slider_OnMove_Hook) Slider_OnMove_Orig = nullptr;

void Selectable_OnMove_Hook(void* self, void* eventData, const MethodInfo* method);
decltype(&Selectable_OnMove_Hook) Selectable_OnMove_Orig = nullptr;

bool InputModule_SendMoveEvent_Hook(void* self, const MethodInfo* method);
decltype(&InputModule_SendMoveEvent_Hook) InputModule_SendMoveEvent_Orig = nullptr;

// ==================== Auto Registration ====================
AutoHookMethod _regInputKeyHandler{
    &_clsInputKeyHandler, "HandleApplyKeyInput", 1, InputKeyHandler_ApplyKey_Hook, &InputKeyHandler_ApplyKey_Orig
};

AutoHookMethod _regSliderOnMove{&_clsSlider, "OnMove", 1, Slider_OnMove_Hook, &Slider_OnMove_Orig};

AutoHookMethod _regSelectableOnMove{&_clsSelectable, "OnMove", 1, Selectable_OnMove_Hook, &Selectable_OnMove_Orig};

AutoHookMethod _regSendMoveEvent{
    &_clsStandaloneInputModule, "SendMoveEventToSelectedObject", 0, InputModule_SendMoveEvent_Hook,
    &InputModule_SendMoveEvent_Orig
};

// ==================== Implementation & Slices ====================

// -------------------- Input Suppression Hooks --------------------

bool EnsureXInput() {
    if (xinputInitialized) {
        return xinputGetState != nullptr;
    }
    xinputInitialized = true;

    HMODULE xinputModule = LoadLibraryW(L"xinput1_4.dll");
    if (!xinputModule) xinputModule = LoadLibraryW(L"xinput1_3.dll");
    if (!xinputModule) xinputModule = LoadLibraryW(L"xinput9_1_0.dll");

    if (xinputModule) {
        xinputGetState = reinterpret_cast<XInputGetState_t>(GetProcAddress(xinputModule, "XInputGetState"));
        log_write<kLog>(L"[camera-input] XInput module loaded successfully\n");
    } else {
        log_write<kLog>(L"[camera-input] Failed to load any XInput DLL\n");
    }
    return xinputGetState != nullptr;
}

// Campus.Common.InputKeyHandler.HandleApplyKeyInput
void InputKeyHandler_ApplyKey_Hook(void* self, int32_t keyCode, const MethodInfo* method) {
    if (IsAnyActive()) {
        return;
    }
    InputKeyHandler_ApplyKey_Orig(self, keyCode, method);
}

// UnityEngine.UI.Slider.OnMove
void Slider_OnMove_Hook(void* self, void* eventData, const MethodInfo* method) {
    if (IsAnyActive()) {
        return;
    }
    Slider_OnMove_Orig(self, eventData, method);
}

// UnityEngine.UI.Selectable.OnMove
void Selectable_OnMove_Hook(void* self, void* eventData, const MethodInfo* method) {
    if (IsAnyActive()) {
        return;
    }
    Selectable_OnMove_Orig(self, eventData, method);
}

// UnityEngine.EventSystems.StandaloneInputModule.SendMoveEventToSelectedObject
bool InputModule_SendMoveEvent_Hook(void* self, const MethodInfo* method) {
    if (IsAnyActive()) {
        return false;
    }
    return InputModule_SendMoveEvent_Orig(self, method);
}

} // namespace

// ==================== Public API ====================

void SetModeActive(Mode mode, bool active) {
    modeActive[static_cast<size_t>(mode)] = active;
}

bool IsModeActive(Mode mode) {
    return modeActive[static_cast<size_t>(mode)];
}

bool IsAnyActive() {
    return modeActive[0] || modeActive[1];
}

FlightInput PollFlightInput(float rotateStep, float tiltStep, float yStep, float focalStep) {
    FlightInput input{};

    bool isKeyDownF8 = (GetAsyncKeyState(VK_F8) & 0x8000) != 0;
    if (isKeyDownF8 && !keyF8WasDown) {
        input.togglePanel = true;
    }
    keyF8WasDown = isKeyDownF8;

    bool isKeyDownN = (GetAsyncKeyState('N') & 0x8000) != 0;
    if (isKeyDownN && !keyNWasDown) {
        input.toggleNoclip = true;
    }
    keyNWasDown = isKeyDownN;

    float moveX = 0.0f;
    float moveZ = 0.0f;
    if (GetAsyncKeyState('W') & 0x8000) moveZ += 1.0f;
    if (GetAsyncKeyState('S') & 0x8000) moveZ -= 1.0f;
    if (GetAsyncKeyState('A') & 0x8000) moveX -= 1.0f;
    if (GetAsyncKeyState('D') & 0x8000) moveX += 1.0f;

    float moveLen = std::sqrt(moveX * moveX + moveZ * moveZ);
    if (moveLen > 1.0f) {
        moveX /= moveLen;
        moveZ /= moveLen;
    }

    if (GetAsyncKeyState('Q') & 0x8000) input.yawDelta -= rotateStep;
    if (GetAsyncKeyState('E') & 0x8000) input.yawDelta += rotateStep;

    if (GetAsyncKeyState('R') & 0x8000) input.pitchDelta += rotateStep;
    if (GetAsyncKeyState('F') & 0x8000) input.pitchDelta -= rotateStep;

    if (GetAsyncKeyState(VK_UP) & 0x8000) input.heightDelta -= yStep;
    if (GetAsyncKeyState(VK_DOWN) & 0x8000) input.heightDelta += yStep;

    if (GetAsyncKeyState(VK_LEFT) & 0x8000) input.rollDelta += tiltStep;
    if (GetAsyncKeyState(VK_RIGHT) & 0x8000) input.rollDelta -= tiltStep;

    if ((GetAsyncKeyState(VK_BACK) & 0x8000) || (GetAsyncKeyState(VK_NUMPAD0) & 0x8000)) {
        input.resetRoll = true;
    }

    if ((GetAsyncKeyState('1') & 0x8000) || (GetAsyncKeyState(VK_NUMPAD1) & 0x8000)) {
        input.focalDelta -= focalStep;
    }
    if ((GetAsyncKeyState('2') & 0x8000) || (GetAsyncKeyState(VK_NUMPAD2) & 0x8000)) {
        input.focalDelta += focalStep;
    }

    if (EnsureXInput()) {
        XINPUT_STATE state{};
        if (xinputGetState(0, &state) == ERROR_SUCCESS) {
            bool isPadR3Down = (state.Gamepad.wButtons & XINPUT_GAMEPAD_RIGHT_THUMB) != 0;
            if (isPadR3Down && !padR3WasDown) {
                input.toggleNoclip = true;
            }
            padR3WasDown = isPadR3Down;

            if (state.Gamepad.wButtons & XINPUT_GAMEPAD_LEFT_SHOULDER) {
                input.heightDelta -= yStep;
            }
            if (state.Gamepad.bLeftTrigger > 30) {
                input.heightDelta += yStep * (static_cast<float>(state.Gamepad.bLeftTrigger) / 255.0f);
            }

            if (std::abs(state.Gamepad.sThumbLX) > XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE) {
                moveX += (static_cast<float>(state.Gamepad.sThumbLX) / 32767.0f);
            }
            if (std::abs(state.Gamepad.sThumbLY) > XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE) {
                moveZ += (static_cast<float>(state.Gamepad.sThumbLY) / 32767.0f);
            }
            float padLen = std::sqrt(moveX * moveX + moveZ * moveZ);
            if (padLen > 1.0f) {
                moveX /= padLen;
                moveZ /= padLen;
            }

            if (std::abs(state.Gamepad.sThumbRX) > XINPUT_GAMEPAD_RIGHT_THUMB_DEADZONE) {
                input.yawDelta += (static_cast<float>(state.Gamepad.sThumbRX) / 32767.0f) * rotateStep;
            }
            if (std::abs(state.Gamepad.sThumbRY) > XINPUT_GAMEPAD_RIGHT_THUMB_DEADZONE) {
                input.pitchDelta += (static_cast<float>(state.Gamepad.sThumbRY) / 32767.0f) * rotateStep;
            }

            if (state.Gamepad.wButtons & XINPUT_GAMEPAD_DPAD_LEFT) {
                input.rollDelta += tiltStep;
            }
            if (state.Gamepad.wButtons & XINPUT_GAMEPAD_DPAD_RIGHT) {
                input.rollDelta -= tiltStep;
            }
        }
    }

    input.moveX = moveX;
    input.moveZ = moveZ;
    return input;
}

} // namespace CameraInput
