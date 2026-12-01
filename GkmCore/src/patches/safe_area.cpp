/**
 * @file safe_area.cpp
 * @brief Simulated cutout and safe-area inset injection for mobile-streamed Windows sessions.
 *
 * Key Mechanisms:
 * - Engine SafeArea Spoof: Hooks `UnityEngine.Screen::get_safeArea_Injected` to subtract
 *   configured top/bottom/left/right pixel insets from the active viewport bounds.
 * - Anchor Offset Override: Hooks `CampusAnchorManager.GetSafeAreaOffsetY/X` so UI modifiers
 *   (`SafeAreaFixContentAreaAnchor`) receive non-zero safe-area offsets when `isSafeAreaSpace` is true.
 * - ADV SafeArea Gate: Forces `ADVAspectFitter.SafeAreaEnabled` when `forceAdv` is active so
 *   dialogue layouts respect the simulated top cutout offset.
 */

#include "core/config/main.hpp"
#include "core/config/safe_area.hpp"
#include "core/hook_engine.hpp"
#include "core/hook_registry.hpp"
#include "core/util/log.hpp"
#include "il2cpp/registry.hpp"
#include "il2cpp/unity/types.hpp"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace {

// ==================== Constants & Types ====================

constexpr bool kLog = true;
constexpr ULONGLONG kLogThrottleMs = 1000;

using ScreenSizeFn = int (*)();
using unity::Rect;

// ==================== IL2CPP Metadata Reflection ====================

il2cpp::AutoClass _clsAnchorMgr{"CampusAnchorManager", "Campus.Common", "Assembly-CSharp"};
il2cpp::AutoClass _clsAdvAspectFitter{"ADVAspectFitter", "Campus.ADV", "ADV.Runtime"};

il2cpp::AutoIcall<ScreenSizeFn> _icallScreenWidth{"UnityEngine.Screen::get_width()"};
il2cpp::AutoIcall<ScreenSizeFn> _icallScreenHeight{"UnityEngine.Screen::get_height()"};

// ==================== Internal State ====================

Rect lastLoggedSafeArea{-9999.0f, -9999.0f, -9999.0f, -9999.0f};
bool wasActiveLogged = false;
ULONGLONG lastAnchorLogTick = 0;
ULONGLONG lastAdvLogTick = 0;

// ==================== Hook Declarations & Orig ====================

void Screen_GetSafeAreaInjected_Hook(Rect* ret);
decltype(&Screen_GetSafeAreaInjected_Hook) Screen_GetSafeAreaInjected_Orig = nullptr;

float CampusAnchor_GetSafeAreaOffsetY_Hook(void* self, bool isSafeAreaSpace, bool isTop, const MethodInfo* method);
decltype(&CampusAnchor_GetSafeAreaOffsetY_Hook) CampusAnchor_GetSafeAreaOffsetY_Orig = nullptr;

float CampusAnchor_GetSafeAreaOffsetX_Hook(void* self, bool isSafeAreaSpace, bool isLeft, const MethodInfo* method);
decltype(&CampusAnchor_GetSafeAreaOffsetX_Hook) CampusAnchor_GetSafeAreaOffsetX_Orig = nullptr;

bool AdvAspectFitter_GetSafeAreaEnabled_Hook(void* self, const MethodInfo* method);
decltype(&AdvAspectFitter_GetSafeAreaEnabled_Hook) AdvAspectFitter_GetSafeAreaEnabled_Orig = nullptr;

void AdvAspectFitter_SetSafeAreaEnabled_Hook(void* self, bool value, const MethodInfo* method);
decltype(&AdvAspectFitter_SetSafeAreaEnabled_Hook) AdvAspectFitter_SetSafeAreaEnabled_Orig = nullptr;

// ==================== Auto Registration ====================

AutoHookIcall _regScreenSafeArea{
    "UnityEngine.Screen::get_safeArea_Injected(UnityEngine.Rect&)",
    Screen_GetSafeAreaInjected_Hook,
    &Screen_GetSafeAreaInjected_Orig,
};

AutoHookMethod _regCampusOffsetY{
    &_clsAnchorMgr,
    "GetSafeAreaOffsetY",
    {"System.Boolean", "System.Boolean"},
    CampusAnchor_GetSafeAreaOffsetY_Hook,
    &CampusAnchor_GetSafeAreaOffsetY_Orig,
};

AutoHookMethod _regCampusOffsetX{
    &_clsAnchorMgr,
    "GetSafeAreaOffsetX",
    {"System.Boolean", "System.Boolean"},
    CampusAnchor_GetSafeAreaOffsetX_Hook,
    &CampusAnchor_GetSafeAreaOffsetX_Orig,
};

AutoHookMethod _regAdvGetSafeAreaEnabled{
    &_clsAdvAspectFitter,
    "get_SafeAreaEnabled",
    0,
    AdvAspectFitter_GetSafeAreaEnabled_Hook,
    &AdvAspectFitter_GetSafeAreaEnabled_Orig,
};

AutoHookMethod _regAdvSetSafeAreaEnabled{
    &_clsAdvAspectFitter,
    "set_SafeAreaEnabled",
    {"System.Boolean"},
    AdvAspectFitter_SetSafeAreaEnabled_Hook,
    &AdvAspectFitter_SetSafeAreaEnabled_Orig,
};

// ==================== Implementation & Slices ====================

// -------------------- Screen SafeArea Calculation --------------------

bool IsSafeAreaActive() {
    return Config::enabled && Config::safeArea.enabled;
}

float ClampInset(float value, int extent) {
    return std::clamp(value, 0.0f, static_cast<float>(std::max(extent - 1, 0)));
}

Rect BuildSafeAreaRect(const Rect& original) {
    using Config::safeArea;
    const int icallW = _icallScreenWidth();
    const int icallH = _icallScreenHeight();
    const int screenW = (icallW > 0) ? icallW : std::max(0, static_cast<int>(std::round(original.x + original.width)));
    const int screenH = (icallH > 0) ? icallH : std::max(0, static_cast<int>(std::round(original.y + original.height)));

    const float left = ClampInset(safeArea.left, screenW);
    float right = ClampInset(safeArea.right, screenW);
    const float bottom = ClampInset(safeArea.bottom, screenH);
    float top = ClampInset(safeArea.top, screenH);

    if (left + right >= static_cast<float>(screenW)) right = 0.0f;
    if (top + bottom >= static_cast<float>(screenH)) top = 0.0f;

    return {
        .x = left,
        .y = bottom,
        .width = std::max(0.0f, static_cast<float>(screenW) - left - right),
        .height = std::max(0.0f, static_cast<float>(screenH) - top - bottom),
    };
}

void LogSafeAreaIfChanged(const Rect& original, const Rect& patched) {
    using Config::safeArea;
    auto changed = [](float a, float b) {
        return std::fabs(a - b) > 0.01f;
    };
    if (!changed(lastLoggedSafeArea.x, patched.x) && !changed(lastLoggedSafeArea.y, patched.y) &&
        !changed(lastLoggedSafeArea.width, patched.width) && !changed(lastLoggedSafeArea.height, patched.height)) {
        return;
    }

    wasActiveLogged = true;
    lastLoggedSafeArea = patched;
    log_write<kLog>(
        L"[safe_area] screen orig=({:.1f},{:.1f},{:.1f},{:.1f}) patched=({:.1f},{:.1f},{:.1f},{:.1f}) "
        L"L/R/T/B={:.1f}/{:.1f}/{:.1f}/{:.1f}\n",
        original.x, original.y, original.width, original.height, patched.x, patched.y, patched.width, patched.height,
        safeArea.left.value, safeArea.right.value, safeArea.top.value, safeArea.bottom.value
    );
}

// UnityEngine.Screen.get_safeArea_Injected
void Screen_GetSafeAreaInjected_Hook(Rect* ret) {
    Rect original{};
    Screen_GetSafeAreaInjected_Orig(&original);
    if (!ret) return;

    if (!IsSafeAreaActive() || !Config::safeArea.hookScreen) {
        *ret = original;
        if (wasActiveLogged) {
            wasActiveLogged = false;
            lastLoggedSafeArea = {-9999.0f, -9999.0f, -9999.0f, -9999.0f};
            log_write<kLog>(L"[safe_area] disabled\n");
        }
        return;
    }

    const Rect patched = BuildSafeAreaRect(original);
    *ret = patched;
    LogSafeAreaIfChanged(original, patched);
}

// -------------------- Anchor Offset & ADV Hooks --------------------

float ResolveAnchorOffset(
    const wchar_t* fnName, const wchar_t* edgeName, bool isSafeAreaSpace, bool isPositiveEdge, float original,
    float positiveInset, float negativeInset
) {
    if (!IsSafeAreaActive() || !Config::safeArea.hookAnchor || !isSafeAreaSpace) return original;

    const float patched = isPositiveEdge ? positiveInset : negativeInset;
    if (const ULONGLONG now = GetTickCount64(); now - lastAnchorLogTick > kLogThrottleMs) {
        lastAnchorLogTick = now;
        log_write<kLog>(
            L"[safe_area] {}(space={}, {}={}) {:.1f} -> {:.1f}\n", fnName, isSafeAreaSpace ? 1 : 0, edgeName,
            isPositiveEdge ? 1 : 0, original, patched
        );
    }
    return patched;
}

bool ResolveAdvSafeAreaEnabled(const wchar_t* fnName, bool originalOrValue) {
    const bool patched = (IsSafeAreaActive() && Config::safeArea.forceAdv) ? true : originalOrValue;
    if (patched != originalOrValue) {
        if (const ULONGLONG now = GetTickCount64(); now - lastAdvLogTick > kLogThrottleMs) {
            lastAdvLogTick = now;
            log_write<kLog>(L"[safe_area] {} {} -> {}\n", fnName, originalOrValue ? 1 : 0, patched ? 1 : 0);
        }
    }
    return patched;
}

// Campus.Common.CampusAnchorManager.GetSafeAreaOffsetY
float CampusAnchor_GetSafeAreaOffsetY_Hook(void* self, bool isSafeAreaSpace, bool isTop, const MethodInfo* method) {
    const float original = CampusAnchor_GetSafeAreaOffsetY_Orig(self, isSafeAreaSpace, isTop, method);
    return ResolveAnchorOffset(
        L"GetSafeAreaOffsetY", L"top", isSafeAreaSpace, isTop, original, Config::safeArea.top.value,
        Config::safeArea.bottom.value
    );
}

// Campus.Common.CampusAnchorManager.GetSafeAreaOffsetX
float CampusAnchor_GetSafeAreaOffsetX_Hook(void* self, bool isSafeAreaSpace, bool isLeft, const MethodInfo* method) {
    const float original = CampusAnchor_GetSafeAreaOffsetX_Orig(self, isSafeAreaSpace, isLeft, method);
    return ResolveAnchorOffset(
        L"GetSafeAreaOffsetX", L"left", isSafeAreaSpace, isLeft, original, Config::safeArea.left.value,
        Config::safeArea.right.value
    );
}

// Campus.ADV.ADVAspectFitter.get_SafeAreaEnabled
bool AdvAspectFitter_GetSafeAreaEnabled_Hook(void* self, const MethodInfo* method) {
    const bool original = AdvAspectFitter_GetSafeAreaEnabled_Orig(self, method);
    return ResolveAdvSafeAreaEnabled(L"get_SafeAreaEnabled", original);
}

// Campus.ADV.ADVAspectFitter.set_SafeAreaEnabled
void AdvAspectFitter_SetSafeAreaEnabled_Hook(void* self, bool value, const MethodInfo* method) {
    const bool patched = ResolveAdvSafeAreaEnabled(L"set_SafeAreaEnabled", value);
    AdvAspectFitter_SetSafeAreaEnabled_Orig(self, patched, method);
}

// -------------------- Config Initialization --------------------

void LoadSafeAreaConfig() {
    if (GetFileAttributesW(Config::safeArea.GetPath().c_str()) == INVALID_FILE_ATTRIBUTES) {
        Config::safeArea.Save();
    } else {
        Config::safeArea.Load();
    }
    lastLoggedSafeArea = {-9999.0f, -9999.0f, -9999.0f, -9999.0f};
    Config::safeArea.DumpToLog();
}

AutoInit _initSafeArea{[] {
    LoadSafeAreaConfig();
    HookEngine::ConfigChanged.subscribe(LoadSafeAreaConfig);
}};

} // namespace
