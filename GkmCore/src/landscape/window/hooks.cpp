/**
 * @file hooks.cpp
 * @brief Window resolution rewriting, orientation lock, and black mask suppression for forced landscape.
 *
 * Key Mechanisms:
 * - Resolution & Style Interception: Detours Screen.SetResolution and Win32 SetWindowPos/MoveWindow
 *   to enforce borderless landscape bounds matching monitor dimensions.
 * - Fade Mask Suppression: Clamps ScreenOrientationManager._fadeGroup alpha to 0 to prevent blackouts.
 * - Orientation & Async Gate Bypass: Enforces LandscapeLeft in WindowManager and short-circuits
 *   AfterChangeOrientationAsync predicate (<AfterChangeOrientationAsync>b__0) to prevent coroutine stalls.
 */

#include "core/hook_registry.hpp"
#include "core/util/log.hpp"
#include "core/util/platform.hpp"
#include "core/config/main.hpp"
#include "il2cpp/unity/object.hpp"
#include "landscape/window/hooks.hpp"
#include "il2cpp/util/code_scan.hpp"
#include "il2cpp/resolve.hpp"

#include <atomic>

namespace Window::Hooks {

namespace {

// ==================== Constants & Types ====================

constexpr bool kLog = true;

struct RefreshRate {
    uint32_t numerator;
    uint32_t denominator;
};

// UnityEngine.ScreenOrientation
enum class ScreenOrientation : int {
    Unknown = 0,
    Portrait = 1,
    PortraitUpsideDown = 2,
    LandscapeLeft = 3,
    LandscapeRight = 4,
    AutoRotation = 5,
};

using SetWindowPosFn = BOOL(WINAPI*)(HWND, HWND, int, int, int, int, UINT);
using MoveWindowFn = BOOL(WINAPI*)(HWND, int, int, int, int, BOOL);
using SetWindowLongAFn = LONG(WINAPI*)(HWND, int, LONG);

// ==================== IL2CPP Metadata Reflection ====================
il2cpp::AutoClass _clsScreenOrientMgr{"ScreenOrientationManager", "Campus.Common", "campus-submodule.Runtime"};
il2cpp::AutoClass _clsCanvasGroup{"CanvasGroup", "UnityEngine", "UnityEngine.UIModule"};
il2cpp::AutoClass _clsWindowMgr{"WindowManager", "Campus.Common.StandAloneWindow", "Assembly-CSharp"};
il2cpp::AutoClass _clsAspectHandler{"AspectRatioHandler", "Campus.Common.StandAloneWindow", "Assembly-CSharp"};

il2cpp::AutoField _offFadeGroup{&_clsScreenOrientMgr, "_fadeGroup"};

// ==================== Internal State ====================
std::atomic<bool> active{false};
RECT layoutBounds{};
RectSize layoutSize{};
void* aspectHandler = nullptr;
void* fadeGroup = nullptr;

// ==================== Hook Declarations & Orig ====================

void Screen_SetResolutionInjected_Hook(int width, int height, int fullscreenMode, RefreshRate* refreshRate);
decltype(&Screen_SetResolutionInjected_Hook) Screen_SetResolutionInjected_Orig = nullptr;

void ScreenOrientMgr_ReleaseBlackMask_Hook(void* self, const MethodInfo* method);
decltype(&ScreenOrientMgr_ReleaseBlackMask_Hook) ScreenOrientMgr_ReleaseBlackMask_Orig = nullptr;

void CanvasGroupSetAlpha_Hook(void* self, float alpha, const MethodInfo* method);
decltype(&CanvasGroupSetAlpha_Hook) CanvasGroupSetAlpha_Orig = nullptr;

void WindowManager_ApplyOrientSettings_Hook(ScreenOrientation orientation, const MethodInfo* method);
decltype(&WindowManager_ApplyOrientSettings_Hook) WindowManager_ApplyOrientSettings_Orig = nullptr;

void AspectHandler_SetAspectRatio_Hook(
    void* self, float newAspectWidth, float newAspectHeight, const MethodInfo* method
);
decltype(&AspectHandler_SetAspectRatio_Hook) AspectHandler_SetAspectRatio_Orig = nullptr;

void AspectHandler_Initialize_Hook(void* self, const MethodInfo* method);
decltype(&AspectHandler_Initialize_Hook) AspectHandler_Initialize_Orig = nullptr;

bool WaitUntilPred_Hook(void* self, const MethodInfo* method);
decltype(&WaitUntilPred_Hook) WaitUntilPred_Orig = nullptr;
void* ResolveWaitUntilPredTarget();

BOOL WINAPI SetWindowPos_Hook(HWND hWnd, HWND hWndInsertAfter, int X, int Y, int cx, int cy, UINT uFlags);
SetWindowPosFn SetWindowPos_Orig = nullptr;

BOOL WINAPI MoveWindow_Hook(HWND hWnd, int X, int Y, int nWidth, int nHeight, BOOL bRepaint);
MoveWindowFn MoveWindow_Orig = nullptr;

LONG WINAPI SetWindowLongA_Hook(HWND hWnd, int nIndex, LONG dwNewLong);
SetWindowLongAFn SetWindowLongA_Orig = nullptr;

// ==================== Auto Registration ====================

AutoHookIcall _regSetRes{
    "UnityEngine.Screen::SetResolution_Injected(System.Int32,System.Int32,UnityEngine.FullScreenMode,UnityEngine."
    "RefreshRate&)",
    Screen_SetResolutionInjected_Hook, &Screen_SetResolutionInjected_Orig
};

AutoHookMethod _regReleaseMask{
    &_clsScreenOrientMgr, "ReleaseFullScreenBlackMask", 0, ScreenOrientMgr_ReleaseBlackMask_Hook,
    &ScreenOrientMgr_ReleaseBlackMask_Orig
};

AutoHookMethod _regSetAlpha{
    &_clsCanvasGroup, "set_alpha", {"System.Single"}, CanvasGroupSetAlpha_Hook, &CanvasGroupSetAlpha_Orig
};

AutoHookMethod _regApplyOrient{
    &_clsWindowMgr,
    "ApplyOrientationSettings",
    {"UnityEngine.ScreenOrientation"},
    WindowManager_ApplyOrientSettings_Hook,
    &WindowManager_ApplyOrientSettings_Orig
};

AutoHookMethod _regSetAspect{
    &_clsAspectHandler,
    "SetAspectRatio",
    {"System.Single", "System.Single"},
    AspectHandler_SetAspectRatio_Hook,
    &AspectHandler_SetAspectRatio_Orig
};

AutoHookMethod _regInitAspect{
    &_clsAspectHandler, "Initialize", 0, AspectHandler_Initialize_Hook, &AspectHandler_Initialize_Orig
};

AutoHookNative _regWaitUntilPred{
    "WaitUntilPred", NativeHookPhase::Deferred, &ResolveWaitUntilPredTarget, WaitUntilPred_Hook, &WaitUntilPred_Orig
};

// Inert unless forced landscape is active; Deferred phase only runs when enabled.
AutoHookNative _regSetWindowPos{
    "SetWindowPos", NativeHookPhase::Deferred, &SetWindowPos, SetWindowPos_Hook, &SetWindowPos_Orig
};

AutoHookNative _regMoveWindow{"MoveWindow", NativeHookPhase::Deferred, &MoveWindow, MoveWindow_Hook, &MoveWindow_Orig};

AutoHookNative _regSetWindowLongA{
    "SetWindowLongA", NativeHookPhase::Deferred, &SetWindowLongA, SetWindowLongA_Hook, &SetWindowLongA_Orig
};

// ==================== Implementation & Slices ====================

// -------------------- Resolution Rewrite --------------------

void RewriteResolution(int& width, int& height) {
    if (active.load(std::memory_order_acquire) && layoutSize.width > 0 && layoutSize.height > 0 &&
        layoutSize != RectSize{width, height}) {
        log_write<kLog>(L"[ori] SetResolution {}x{} -> {}x{}\n", width, height, layoutSize.width, layoutSize.height);
        width = layoutSize.width;
        height = layoutSize.height;
    }
}

// UnityEngine.Screen.SetResolution_Injected
void Screen_SetResolutionInjected_Hook(int width, int height, int fullscreenMode, RefreshRate* refreshRate) {
    RewriteResolution(width, height);
    Screen_SetResolutionInjected_Orig(width, height, fullscreenMode, refreshRate);
}

// -------------------- Fade Mask Suppression --------------------

// Campus.Common.ScreenOrientationManager.ReleaseFullScreenBlackMask
void ScreenOrientMgr_ReleaseBlackMask_Hook(void* self, const MethodInfo* method) {
    if (void* group = _offFadeGroup.Ref(self); group && group != fadeGroup) {
        fadeGroup = group;
        log_write<kLog>(L"[ori] captured fadeGroup {:p}\n", group);
    }
    ScreenOrientMgr_ReleaseBlackMask_Orig(self, method);
}

// UnityEngine.CanvasGroup.set_alpha
void CanvasGroupSetAlpha_Hook(void* self, float alpha, const MethodInfo* method) {
    if (active.load(std::memory_order_acquire) && self == fadeGroup) alpha = 0.0f;
    CanvasGroupSetAlpha_Orig(self, alpha, method);
}

// -------------------- Aspect Ratio Clamp --------------------

// Campus.Common.StandAloneWindow.WindowManager.ApplyOrientationSettings
void WindowManager_ApplyOrientSettings_Hook(ScreenOrientation orientation, const MethodInfo* method) {
    if (active.load(std::memory_order_acquire)) orientation = ScreenOrientation::LandscapeLeft;
    WindowManager_ApplyOrientSettings_Orig(orientation, method);
}

// Campus.Common.StandAloneWindow.AspectRatioHandler.SetAspectRatio
void AspectHandler_SetAspectRatio_Hook(
    void* self, float newAspectWidth, float newAspectHeight, const MethodInfo* method
) {
    if (!aspectHandler) log_write<kLog>(L"[ori] SetAspectRatio captured instance {:p}\n", self);
    aspectHandler = self;
    if (active.load(std::memory_order_acquire) && layoutSize.width > 0 && layoutSize.height > 0) {
        newAspectWidth = static_cast<float>(layoutSize.width);
        newAspectHeight = static_cast<float>(layoutSize.height);
    }
    AspectHandler_SetAspectRatio_Orig(self, newAspectWidth, newAspectHeight, method);
}

// Campus.Common.StandAloneWindow.AspectRatioHandler.Initialize
void AspectHandler_Initialize_Hook(void* self, const MethodInfo* method) {
    if (!aspectHandler) log_write<kLog>(L"[ori] Initialize captured instance {:p}\n", self);
    aspectHandler = self;
    AspectHandler_Initialize_Orig(self, method);
}

// -------------------- WaitUntil Gate Bypass --------------------

bool WaitUntilPred_Hook(void* self, const MethodInfo* method) {
    if (active.load(std::memory_order_acquire)) return true;
    return WaitUntilPred_Orig(self, method);
}

// Resolved by behavior scan (method name is compiler-generated); null skips the hook.
void* ResolveWaitUntilPredTarget() {
    il2cpp::Class* klass = il2cpp::FindClass("ScreenOrientationManager", "Campus.Common", "campus-submodule.Runtime");
    if (!klass) return nullptr;

    MethodInfo* found = il2cpp::FindNestedMethod(klass, [](const MethodInfo* method) {
        if (il2cpp::method_get_param_count(method) != 0 || !il2cpp::MethodReturns(method, "System.Boolean"))
            return false;
        void* methodPtr = il2cpp::MethodPointer(method);
        return methodPtr &&
            il2cpp::code_scan::CallsIcall(static_cast<const uint8_t*>(methodPtr), "UnityEngine.Screen::get_width()") &&
            il2cpp::code_scan::CallsIcall(static_cast<const uint8_t*>(methodPtr), "UnityEngine.Screen::get_height()");
    });
    if (!found) {
        log_write<kLog>(L"[ori] WaitUntilPred: no method calls both Screen icalls\n");
        return nullptr;
    }

    return il2cpp::MethodPointer(found);
}

// -------------------- Win32 Window Hooks --------------------

BOOL WINAPI SetWindowPos_Hook(HWND hWnd, HWND hWndInsertAfter, int X, int Y, int cx, int cy, UINT uFlags) {
    if (active.load(std::memory_order_acquire) && hWnd == GetHWnd() && layoutSize.width > 0 && layoutSize.height > 0) {
        if (!(uFlags & SWP_NOMOVE)) {
            X = layoutBounds.left;
            Y = layoutBounds.top;
        }
        if (!(uFlags & SWP_NOSIZE)) {
            cx = layoutSize.width;
            cy = layoutSize.height;
        }
    }
    return SetWindowPos_Orig(hWnd, hWndInsertAfter, X, Y, cx, cy, uFlags);
}

BOOL WINAPI MoveWindow_Hook(HWND hWnd, int X, int Y, int nWidth, int nHeight, BOOL bRepaint) {
    if (active.load(std::memory_order_acquire) && hWnd == GetHWnd() && layoutSize.width > 0 && layoutSize.height > 0) {
        X = layoutBounds.left;
        Y = layoutBounds.top;
        nWidth = layoutSize.width;
        nHeight = layoutSize.height;
    }
    return MoveWindow_Orig(hWnd, X, Y, nWidth, nHeight, bRepaint);
}

LONG WINAPI SetWindowLongA_Hook(HWND hWnd, int nIndex, LONG dwNewLong) {
    if (nIndex == GWL_STYLE && Config::enabled && active.load(std::memory_order_acquire) && hWnd == GetHWnd()) {
        dwNewLong &= ~(WS_CAPTION | WS_SYSMENU | WS_THICKFRAME);
        dwNewLong |= WS_VISIBLE;
    }
    return SetWindowLongA_Orig(hWnd, nIndex, dwNewLong);
}

} // namespace

// ==================== Public API ====================

void SetActive(bool enabled) {
    active.store(enabled, std::memory_order_release);
}

void SetLayoutBounds(const RECT& bounds) {
    layoutBounds = bounds;
    layoutSize = GetRectSize(bounds);
}

void SetAspectRatio(float width, float height) {
    if (!unity::GetNativePtr(aspectHandler)) {
        aspectHandler = nullptr;
        auto objs = unity::FindAllObjects(&_clsAspectHandler);
        if (!objs.empty()) {
            aspectHandler = objs[0];
        }
    }
    if (!aspectHandler) {
        log_write<kLog>(L"[ori] SetAspectRatio skipped: AspectRatioHandler instance not found\n");
        return;
    }
    AspectHandler_SetAspectRatio_Orig(aspectHandler, width, height, nullptr);
    log_write<kLog>(L"[ori] AspectRatioHandler.Aspect forced to {}x{} (ratio={:.3f})\n", width, height, width / height);
}

} // namespace Window::Hooks
