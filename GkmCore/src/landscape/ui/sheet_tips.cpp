/**
 * @file sheet_tips.cpp
 * @brief Tutorial tips sheet scaling and height override for landscape mode.
 *
 * Key Mechanisms:
 * - Content Height Override: Overrides `SheetCommonView.GetMaxContentHeight` to return 1760px (portrait reference)
 *   instead of 640px, avoiding compressed layouts and button clipping.
 * - Sheet Root Scale: Scales `_sheetRoot` down to 0.6x (~1056/1760) to fit within the 1080p canvas while preserving
 *   full-bleed coverage for modal background scrims.
 * - Orientation Responsiveness: Subscribes to `State::OrientChanged` and hooks `SetPage` / `Initialize` to toggle
 *   scaling between landscape (0.6x) and portrait (1.0x).
 */

#include "il2cpp/unity/object.hpp"
#include "il2cpp/unity/transform.hpp"
#include "core/hook_registry.hpp"
#include "core/util/log.hpp"
#include "state/state_core.hpp"

#include <windows.h>

namespace {

// ==================== Constants & Types ====================
constexpr bool kLog = true;
constexpr float kLandscapeScale = 0.6f; // 1056 / 1760; fits the 1080p canvas
constexpr float kSheetHeight = 1760.0f; // portrait GetMaxContentHeight result

// ==================== IL2CPP Metadata Reflection ====================
il2cpp::AutoClass _clsTipsSheet{"TutorialTipsSheetView", "Campus.Common", "Assembly-CSharp"};
il2cpp::AutoClass _clsSheetView{"SheetViewBase", "Campus.Common", "Assembly-CSharp"};
il2cpp::AutoClass _clsSheetCommon{"SheetCommonView", "Campus.Common", "Assembly-CSharp"};

il2cpp::AutoField _offCommonView{&_clsSheetView, "_commonView"};
il2cpp::AutoField _offSheetRoot{&_clsSheetCommon, "_sheetRoot"};

// ==================== Hook Declarations & Orig ====================
float SheetCommonView_GetMaxContentHeight_Hook(void* self, const MethodInfo* method);
decltype(&SheetCommonView_GetMaxContentHeight_Hook) SheetCommonView_GetMaxContentHeight_Orig = nullptr;

void TutorialTipsSheetView_SetPage_Hook(void* self, int page, int max, const MethodInfo* method);
decltype(&TutorialTipsSheetView_SetPage_Hook) TutorialTipsSheetView_SetPage_Orig = nullptr;

void TutorialTipsSheetView_Initialize_Hook(void* self, int page, int max, void* current, const MethodInfo* method);
decltype(&TutorialTipsSheetView_Initialize_Hook) TutorialTipsSheetView_Initialize_Orig = nullptr;

// ==================== Auto Registration ====================
AutoHookMethod _regSetPage{
    &_clsTipsSheet,
    "SetPage",
    {"System.Int32", "System.Int32"},
    TutorialTipsSheetView_SetPage_Hook,
    &TutorialTipsSheetView_SetPage_Orig
};

AutoHookMethod _regInitialize{
    &_clsTipsSheet,
    "Initialize",
    {"System.Int32", "System.Int32", "System.ValueTuple<System.String,System.String>"},
    TutorialTipsSheetView_Initialize_Hook,
    &TutorialTipsSheetView_Initialize_Orig
};

AutoHookMethod _regGetMaxContentHeight{
    &_clsSheetCommon, "GetMaxContentHeight", 0, SheetCommonView_GetMaxContentHeight_Hook,
    &SheetCommonView_GetMaxContentHeight_Orig
};

// ==================== Implementation & Slices ====================

// -------------------- Tips Sheet Layout Helpers --------------------

bool IsLandscape() {
    return State::GetOrient() == State::O_LANDSCAPE;
}

bool IsTipsSheet(void* sheetCommon) {
    if (!unity::GetNativePtr(sheetCommon)) return false;
    void* gameObject = unity::GetGameObject(sheetCommon);
    return unity::GetName(gameObject).contains(L"TutorialTips");
}

// Target _sheetRoot rather than the sheet transform so the full-screen background isn't scaled.
void* GetSheetRootTransform(void* view) {
    void* commonView = _offCommonView.Ref(view);
    void* sheetRoot = _offSheetRoot.Ref(commonView);
    void* gameObject = unity::GetGameObject(sheetRoot);
    return unity::GetGameObjectTransform(gameObject);
}

void ApplyTipsScale(void* view, bool landscape) {
    void* rootTransform = GetSheetRootTransform(view);
    void* nativeRoot = unity::GetNativePtr(rootTransform);
    if (!nativeRoot) return;

    float scaleFactor = landscape ? kLandscapeScale : 1.0f;
    unity::Vector3 newScale{scaleFactor, scaleFactor, 1.0f};
    unity::SetLocalScale(nativeRoot, &newScale);

    void* gameObject = unity::GetGameObject(rootTransform);
    std::wstring_view name = gameObject ? unity::GetName(gameObject) : L"(no-go)";
    log_write<kLog>(
        L"[tips] {} sheetRoot '{}' scale->({:.2f},{:.2f})\n", landscape ? L"landscape" : L"portrait", name, newScale.x,
        newScale.y
    );
}

// -------------------- Height Override Hook --------------------
// Source fix: report the portrait height in landscape so the layout group
// drives sheetRoot and all children (buttons) for the tall container.

// Campus.Common.SheetCommonView.GetMaxContentHeight
float SheetCommonView_GetMaxContentHeight_Hook(void* self, const MethodInfo* method) {
    float height = SheetCommonView_GetMaxContentHeight_Orig(self, method);
    if (IsLandscape() && IsTipsSheet(self) && height != kSheetHeight) {
        log_write<kLog>(L"[tips] GetMaxContentHeight {:.0f}->{:.0f}\n", height, kSheetHeight);
        height = kSheetHeight;
    }
    return height;
}

// -------------------- Page Lifecycle Hooks --------------------

// Campus.Common.TutorialTipsSheetView.SetPage
void TutorialTipsSheetView_SetPage_Hook(void* self, int page, int max, const MethodInfo* method) {
    TutorialTipsSheetView_SetPage_Orig(self, page, max, method);
    ApplyTipsScale(self, IsLandscape());
}

// Campus.Common.TutorialTipsSheetView.Initialize
void TutorialTipsSheetView_Initialize_Hook(void* self, int page, int max, void* current, const MethodInfo* method) {
    TutorialTipsSheetView_Initialize_Orig(self, page, max, current, method);
    ApplyTipsScale(self, IsLandscape());
}

AutoInit _subOrient{[] {
    State::OrientChanged.subscribe([](State::Orient, State::Orient) {
        for (auto* view : unity::FindAllObjects(&_clsTipsSheet)) {
            if (!unity::GetNativePtr(view)) continue;
            ApplyTipsScale(view, IsLandscape());
        }
    });
}};

} // namespace
