/**
 * @file touch_coord.cpp
 * @brief Screen dimension spoofing and press-time drag correction resync for landscape UI.
 *
 * Key Mechanisms:
 * - Drag Sensitivity Fix: Landscape `Screen` dimensions distort the `1080 / width` and `1920 / height`
 *   drag correction factors, so init scopes report portrait dimensions instead.
 * - Scoped RAII Spoofing: `thread_local` depth counters bound the spoof to synchronous init calls; engine
 *   and `CheckDragAsync` queries keep the true physical dimensions.
 * - Press-Time Resync: `HandPresenter` caches both corrections once per exam while `CheckDragAsync` reads
 *   the live `Screen.width`, desyncing them after any window change. They are re-derived as
 *   `viewCorr / scaleFactor` and `1 / scaleFactor` before a press is delegated (identity in portrait).
 */

#include "core/hook_registry.hpp"
#include "core/util/log.hpp"
#include "core/util/platform.hpp"
#include "il2cpp/unity/object.hpp"
#include "il2cpp/unity/types.hpp"

#include <cmath>
#include <windows.h>

namespace {

// ==================== Constants & Types ====================

constexpr bool kLog = true;

constexpr int kPortraitScreenWidth = 1080;
constexpr int kPortraitScreenHeight = 1920;

// Relative tolerance before rewriting a cached correction (portrait reads agree to well under 0.1%).
constexpr float kCorrectionTolerance = 0.002f;

struct SpoofAxes {
    bool width = false;
    bool height = false;
};

// Drag corrections as cached by the game, plus the live values needed to re-derive them.
struct HandState {
    float widthCorrection = 0.0f;
    float heightCorrection = 0.0f;
    float viewCorrection = 0.0f;
    float canvasScaleFactor = 0.0f;
};

// ==================== IL2CPP Metadata Reflection ====================

il2cpp::AutoClass _clsHandPresenter{"HandPresenter", "Campus.InGame.Exam", "Assembly-CSharp"};
il2cpp::AutoClass _clsHandView{"HandView", "Campus.InGame.Exam", "Assembly-CSharp"};
il2cpp::AutoClass _clsSchedStepView{"ScheduleScreenStepView", "Campus.InGame.Schedule", "Assembly-CSharp"};
il2cpp::AutoClass _clsRefineSchedStepView{"RefineScheduleScreenStepView", "Campus.InGame.Refine", "Assembly-CSharp"};
il2cpp::AutoClass _clsSchedBusinessView{"ScheduleBusinessScreenView", "Campus.InGame", "Assembly-CSharp"};
il2cpp::AutoClass _clsCanvas{"Canvas", "UnityEngine", "UnityEngine.UIModule"};

using CanvasGetScaleFactor_t = float (*)(void* self, const MethodInfo* method);
il2cpp::AutoMethod<CanvasGetScaleFactor_t> _fnCanvasScaleFactor{&_clsCanvas, "get_scaleFactor"};

// `HandPresenter` / `HandView` cached drag corrections (see devlog/40 and devlog/84).
il2cpp::AutoField _offPresenterView{&_clsHandPresenter, "_view"};
il2cpp::AutoField _offPresenterWidthCorr{&_clsHandPresenter, "_screenWidthCorrection"};
il2cpp::AutoField _offPresenterHeightCorr{&_clsHandPresenter, "_screenHeightCorrection"};
il2cpp::AutoField _offViewWidthCorr{&_clsHandView, "_screenWidthCorrection"};

// ==================== Internal State ====================

thread_local int spoofWidthDepth = 0;
thread_local int spoofHeightDepth = 0;

// ==================== Shared Helpers ====================

bool IsLandscapeWindow() {
    return GetClientSize().transform(&RectSize::IsLandscape).value_or(false);
}

// ==================== Hook Declarations & Orig ====================

int Screen_GetWidth_Hook();
int Screen_GetHeight_Hook();
void HandPresenter_Initialize_Hook(void* self, int type, void* characterId, int limitCount, const MethodInfo* method);
void HandPresenter_OnPressCallback_Hook(void* self, bool isPress, void* gesture, const MethodInfo* method);
void SchedStepView_SetScheduleStep_Hook(void* self, void* stepDataList, const MethodInfo* method);
void RefineSchedStep_SetScheduleStep_Hook(void* self, void* stepInfoList, const MethodInfo* method);
void SchedBizView_SetView_Hook(void* self, void* businessList, const MethodInfo* method);

decltype(&Screen_GetWidth_Hook) Screen_GetWidth_Orig = nullptr;
decltype(&Screen_GetHeight_Hook) Screen_GetHeight_Orig = nullptr;
decltype(&HandPresenter_Initialize_Hook) HandPresenter_Initialize_Orig = nullptr;
decltype(&HandPresenter_OnPressCallback_Hook) HandPresenter_OnPressCallback_Orig = nullptr;
decltype(&SchedStepView_SetScheduleStep_Hook) SchedStepView_SetScheduleStep_Orig = nullptr;
decltype(&RefineSchedStep_SetScheduleStep_Hook) RefineSchedStep_SetScheduleStep_Orig = nullptr;
decltype(&SchedBizView_SetView_Hook) SchedBizView_SetView_Orig = nullptr;

// ==================== Auto Registration ====================

AutoHookIcall _regScreenWidth{"UnityEngine.Screen::get_width()", Screen_GetWidth_Hook, &Screen_GetWidth_Orig};

AutoHookIcall _regScreenHeight{"UnityEngine.Screen::get_height()", Screen_GetHeight_Hook, &Screen_GetHeight_Orig};

AutoHookMethod _regHandInit{
    &_clsHandPresenter,
    "Initialize",
    {"Campus.Common.Proto.Client.Enums.ProduceParameterType", "System.String", "System.Int32"},
    HandPresenter_Initialize_Hook,
    &HandPresenter_Initialize_Orig
};

// Press-time correction resync; `OnPressCallback` is the last point before `selectX` is derived.
AutoHookMethod _regHandPress{
    &_clsHandPresenter,
    "OnPressCallback",
    2,
    HandPresenter_OnPressCallback_Hook,
    &HandPresenter_OnPressCallback_Orig
};

AutoHookMethod _regSchedStep{
    &_clsSchedStepView,
    "SetScheduleStep",
    {"System.Collections.Generic.IReadOnlyList<Campus.InGame.ProduceStepData>"},
    SchedStepView_SetScheduleStep_Hook,
    &SchedStepView_SetScheduleStep_Orig
};

AutoHookMethod _regRefineSchedStep{
    &_clsRefineSchedStepView,
    "SetScheduleStep",
    {"System.Collections.Generic.IReadOnlyList<Campus.InGame.Refine.RefineScheduleStepInfo>"},
    RefineSchedStep_SetScheduleStep_Hook,
    &RefineSchedStep_SetScheduleStep_Orig
};

AutoHookMethod _regSchedBusinessSetView{
    &_clsSchedBusinessView,
    "SetView",
    {"System.Collections.Generic.List<Campus.Common.Proto.Client.Transaction.UserProduceProgressBusiness>"},
    SchedBizView_SetView_Hook,
    &SchedBizView_SetView_Orig
};

// ==================== Implementation & Slices ====================

// -------------------- Correction Resync --------------------

HandState ReadHandState(void* presenter) {
    HandState state{};

    if (void* view = _offPresenterView.Ref(presenter)) {
        state.viewCorrection = _offViewWidthCorr.Read<float>(view);
        if (void* canvas = unity::GetComponentInParent(view, &_clsCanvas); unity::GetNativePtr(canvas)) {
            state.canvasScaleFactor = _fnCanvasScaleFactor(canvas, nullptr);
        }
    }

    state.widthCorrection = _offPresenterWidthCorr.Read<float>(presenter);
    state.heightCorrection = _offPresenterHeightCorr.Read<float>(presenter);
    return state;
}

// `selectX` must scale with the visual card layout (`viewCorrection`) over the Canvas pixel scale; the same
// scale factor maps the vertical drag thresholds. See devlog/84 for the derivation and measurements.
void ResyncHandCorrection(void* presenter) {
    if (!_offPresenterWidthCorr || !_offPresenterHeightCorr) return;

    const HandState state = ReadHandState(presenter);
    if (state.canvasScaleFactor <= 1e-4f || state.viewCorrection <= 1e-4f) return;

    const float targetWidth = state.viewCorrection / state.canvasScaleFactor;
    const float targetHeight = 1.0f / state.canvasScaleFactor;
    const bool widthStale = std::fabs(state.widthCorrection - targetWidth) > kCorrectionTolerance * targetWidth;
    const bool heightStale = std::fabs(state.heightCorrection - targetHeight) > kCorrectionTolerance * targetHeight;
    if (!widthStale && !heightStale) return;

    if (widthStale) _offPresenterWidthCorr.Write(presenter, targetWidth);
    if (heightStale) _offPresenterHeightCorr.Write(presenter, targetHeight);

    log_write<kLog>(
        L"[hand] resync corrW {:.4f} -> {:.4f}, corrH {:.4f} -> {:.4f} (viewCorr={:.4f}, sf={:.4f})\n",
        state.widthCorrection,
        widthStale ? targetWidth : state.widthCorrection,
        state.heightCorrection,
        heightStale ? targetHeight : state.heightCorrection,
        state.viewCorrection,
        state.canvasScaleFactor
    );
}

// -------------------- Spoof Scope Guards --------------------

struct ScreenSpoofGuard {
    SpoofAxes axes;

    explicit ScreenSpoofGuard(SpoofAxes spoofAxes) : axes(spoofAxes) {
        if (axes.width) ++spoofWidthDepth;
        if (axes.height) ++spoofHeightDepth;
    }

    ~ScreenSpoofGuard() {
        if (axes.width) --spoofWidthDepth;
        if (axes.height) --spoofHeightDepth;
    }

    ScreenSpoofGuard(const ScreenSpoofGuard&) = delete;
    ScreenSpoofGuard& operator=(const ScreenSpoofGuard&) = delete;
};

// -------------------- Hook Bodies --------------------

// Campus.InGame.Exam.HandPresenter.Initialize
void HandPresenter_Initialize_Hook(void* self, int type, void* characterId, int limitCount, const MethodInfo* method) {
    ScreenSpoofGuard guard{{
        .width = true,
        .height = true,
    }};
    HandPresenter_Initialize_Orig(self, type, characterId, limitCount, method);
}

// Campus.InGame.Exam.HandPresenter.OnPressCallback
void HandPresenter_OnPressCallback_Hook(void* self, bool isPress, void* gesture, const MethodInfo* method) {
    // Must run before the original: `selectX` is derived from the cached corrections inside this call chain.
    ResyncHandCorrection(self);

    HandPresenter_OnPressCallback_Orig(self, isPress, gesture, method);
}

// Campus.InGame.Schedule.ScheduleScreenStepView.SetScheduleStep
void SchedStepView_SetScheduleStep_Hook(void* self, void* stepDataList, const MethodInfo* method) {
    ScreenSpoofGuard guard{{
        .width = true,
    }};
    SchedStepView_SetScheduleStep_Orig(self, stepDataList, method);
}

// Campus.InGame.Refine.RefineScheduleScreenStepView.SetScheduleStep
void RefineSchedStep_SetScheduleStep_Hook(void* self, void* stepInfoList, const MethodInfo* method) {
    ScreenSpoofGuard guard{{
        .width = true,
    }};
    RefineSchedStep_SetScheduleStep_Orig(self, stepInfoList, method);
}

// Campus.InGame.ScheduleBusinessScreenView.SetView
void SchedBizView_SetView_Hook(void* self, void* businessList, const MethodInfo* method) {
    ScreenSpoofGuard guard{{
        .height = true,
    }};
    SchedBizView_SetView_Orig(self, businessList, method);
}

// -------------------- Screen Dimension Spoofing --------------------

// UnityEngine.Screen.get_width
int Screen_GetWidth_Hook() {
    if (spoofWidthDepth > 0 && IsLandscapeWindow()) {
        return kPortraitScreenWidth;
    }
    return Screen_GetWidth_Orig();
}

// UnityEngine.Screen.get_height
int Screen_GetHeight_Hook() {
    if (spoofHeightDepth > 0 && IsLandscapeWindow()) {
        return kPortraitScreenHeight;
    }
    return Screen_GetHeight_Orig();
}

} // namespace
