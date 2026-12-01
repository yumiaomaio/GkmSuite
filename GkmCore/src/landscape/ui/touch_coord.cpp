/**
 * @file touch_coord.cpp
 * @brief Scoped Screen dimension spoofing for drag/touch UI sensitivity in landscape.
 *
 * Key Mechanisms:
 * - Touch Drag Sensitivity Fix: In forced landscape, `Screen.get_width()` and `Screen.get_height()` return
 *   landscape dimensions, distorting `BaseWidth / width` (1080) and `BaseHeight / height` (1920) drag
 *   correction factors.
 * - Scoped RAII Spoofing: Hooks synchronous init entry points using `thread_local` depth counters, avoiding
 *   fragile bytecode offset scanning since none of the target init paths invoke nested `Screen` queries.
 * - Selective Dimension Return: Returns logical portrait dimensions (1080x1920) only within active init
 *   scopes, leaving `CheckDragAsync` and general engine queries on true physical dimensions.
 */

#include "core/hook_registry.hpp"
#include "core/util/platform.hpp"

namespace {

// ==================== Constants & Types ====================

constexpr int kPortraitScreenWidth = 1080;
constexpr int kPortraitScreenHeight = 1920;

struct SpoofAxes {
    bool width = false;
    bool height = false;
};

// ==================== IL2CPP Metadata Reflection ====================

il2cpp::AutoClass _clsHandPresenter{"HandPresenter", "Campus.InGame.Exam", "Assembly-CSharp"};
il2cpp::AutoClass _clsSchedStepView{"ScheduleScreenStepView", "Campus.InGame.Schedule", "Assembly-CSharp"};
il2cpp::AutoClass _clsRefineSchedStepView{"RefineScheduleScreenStepView", "Campus.InGame.Refine", "Assembly-CSharp"};
il2cpp::AutoClass _clsSchedBusinessView{"ScheduleBusinessScreenView", "Campus.InGame", "Assembly-CSharp"};

// ==================== Internal State ====================

thread_local int spoofWidthDepth = 0;
thread_local int spoofHeightDepth = 0;

// ==================== Hook Declarations & Orig ====================

int Screen_GetWidth_Hook();
int Screen_GetHeight_Hook();
void HandPresenter_Initialize_Hook(void* self, int type, void* characterId, int limitCount, const MethodInfo* method);
void SchedStepView_SetScheduleStep_Hook(void* self, void* stepDataList, const MethodInfo* method);
void RefineSchedStep_SetScheduleStep_Hook(void* self, void* stepInfoList, const MethodInfo* method);
void SchedBizView_SetView_Hook(void* self, void* businessList, const MethodInfo* method);

decltype(&Screen_GetWidth_Hook) Screen_GetWidth_Orig = nullptr;
decltype(&Screen_GetHeight_Hook) Screen_GetHeight_Orig = nullptr;
decltype(&HandPresenter_Initialize_Hook) HandPresenter_Initialize_Orig = nullptr;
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

// Campus.InGame.Exam.HandPresenter.Initialize
void HandPresenter_Initialize_Hook(void* self, int type, void* characterId, int limitCount, const MethodInfo* method) {
    ScreenSpoofGuard guard{{
        .width = true,
        .height = true,
    }};
    HandPresenter_Initialize_Orig(self, type, characterId, limitCount, method);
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

bool IsLandscapeWindow() {
    return GetClientSize().transform(&RectSize::IsLandscape).value_or(false);
}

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
