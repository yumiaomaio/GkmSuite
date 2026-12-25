/**
 * @file produce_effects.cpp
 * @brief Landscape adaptation for Produce transitions, memory-generation backgrounds, and Gasha SSR effects.
 *
 * Key Mechanisms:
 * - Lifecycle-Direct Hooks: Hooks `ExamTransition`, `ProduceScenePresenter.PlayExamWeeklyTransitionAsync`
 *   (since `ProduceSceneView.PlayExamWeeklyTransitionAsync` is inlined into its state machine),
 *   `ExamScreenView.PlayHardTransitionTween`, `MemoryGenerationBackGroundEffectView.PlayAnimation`,
 *   `SelectionMemoryGenBackgroundAnimation.PlayAnimation`, and `GashaSupportCardAnimationPresenter.PlayAnimationAsync`.
 * - Timeline Track Isolation: Protects Timeline `ScaleTrack` bindings on `HardRoot/Bg` and `WhiteBg` by
 *   expanding `sizeDelta.x` rather than `localScale.x`.
 * - Shared Deco Tiling: Reuses `ExtendAdvLoadingDecoPattern` on memory-gen and Gasha SSR backgrounds.
 */

#include "core/hook_registry.hpp"
#include "il2cpp/unity/transform.hpp"
#include "landscape/anim/anim_utils.hpp"
#include "state/state_core.hpp"

#include <algorithm>

namespace {

// ==================== Constants & Types ====================
constexpr float kExamHardBgBaseWidth = 2338.0f;
constexpr float kMemGenBgBaseWidth = 3000.0f;

// ==================== IL2CPP Metadata Reflection ====================
il2cpp::AutoClass _clsExamTransition{"ExamTransition", "Campus.InGame", "Assembly-CSharp"};
il2cpp::AutoClass _clsProduceScenePresenter{"ProduceScenePresenter", "Campus.InGame.Produce", "Assembly-CSharp"};
il2cpp::AutoClass _clsProduceSceneView{"ProduceSceneView", "Campus.InGame.Produce", "Assembly-CSharp"};
il2cpp::AutoClass _clsExamScreenView{"ExamScreenView", "Campus.InGame.Exam", "Assembly-CSharp"};
il2cpp::AutoClass _clsMemGenBgView{"MemoryGenerationBackGroundEffectView", "Campus.InGame.Produce", "Assembly-CSharp"};
il2cpp::AutoClass _clsSelectMemGenBg{
    "SelectionMemoryGenBackgroundAnimation", "Campus.InGame.Produce", "Assembly-CSharp"
};
il2cpp::AutoClass _clsGashaSupportAnim{"GashaSupportCardAnimationPresenter", "Campus.OutGame", "Assembly-CSharp"};

il2cpp::DynamicField _offProduceSceneView{"_view"};
il2cpp::AutoField _offWeeklyTransPlayer{&_clsProduceSceneView, "_weeklyTransitionPlayer"};
il2cpp::AutoField _offHardTransPlayer{&_clsExamScreenView, "_hardTransitionPlayer"};

// ==================== Hook Declarations & Orig ====================
LandscapeAnim::UniTaskStub* ExamTransition_PlayNormal_Hook(
    LandscapeAnim::UniTaskStub* ret, void* self, bool isSpExam, void* cancelToken, const MethodInfo* method
);
decltype(&ExamTransition_PlayNormal_Hook) ExamTransition_PlayNormal_Orig = nullptr;

LandscapeAnim::UniTaskStub* ExamTransition_PlayHard_Hook(
    LandscapeAnim::UniTaskStub* ret, void* self, int type, void* cancelToken, const MethodInfo* method
);
decltype(&ExamTransition_PlayHard_Hook) ExamTransition_PlayHard_Orig = nullptr;

LandscapeAnim::UniTaskStub* ProduceScenePresenter_PlayWeeklyTrans_Hook(
    LandscapeAnim::UniTaskStub* ret, void* self, bool visible, void* characterColor, void* cancelToken,
    const MethodInfo* method
);
decltype(&ProduceScenePresenter_PlayWeeklyTrans_Hook) ProduceScenePresenter_PlayWeeklyTrans_Orig = nullptr;

void* ExamScreenView_PlayHardTrans_Hook(void* self, bool isIn, const MethodInfo* method);
decltype(&ExamScreenView_PlayHardTrans_Hook) ExamScreenView_PlayHardTrans_Orig = nullptr;

void MemGenBgView_SetData_Hook(void* self, void* characterId, bool isTrueEnd, bool isHif, const MethodInfo* method);
decltype(&MemGenBgView_SetData_Hook) MemGenBgView_SetData_Orig = nullptr;

void MemGenBgView_PlayAnimation_Hook(void* self, const MethodInfo* method);
decltype(&MemGenBgView_PlayAnimation_Hook) MemGenBgView_PlayAnimation_Orig = nullptr;

void SelectMemGenBg_PlayAnimation_Hook(void* self, const MethodInfo* method);
decltype(&SelectMemGenBg_PlayAnimation_Hook) SelectMemGenBg_PlayAnimation_Orig = nullptr;

LandscapeAnim::UniTaskStub* GashaSupportAnim_PlayAsync_Hook(
    LandscapeAnim::UniTaskStub* ret, void* self, void* cancelToken, const MethodInfo* method
);
decltype(&GashaSupportAnim_PlayAsync_Hook) GashaSupportAnim_PlayAsync_Orig = nullptr;

// ==================== Auto Registration ====================
AutoHookMethod _regExamTransNormal{
    &_clsExamTransition, "PlayNormalExamAsync", 2, ExamTransition_PlayNormal_Hook, &ExamTransition_PlayNormal_Orig
};
AutoHookMethod _regExamTransHard{
    &_clsExamTransition, "PlayHardExamAsync", 2, ExamTransition_PlayHard_Hook, &ExamTransition_PlayHard_Orig
};
AutoHookMethod _regWeeklyTrans{
    &_clsProduceScenePresenter, "PlayExamWeeklyTransitionAsync", 3, ProduceScenePresenter_PlayWeeklyTrans_Hook,
    &ProduceScenePresenter_PlayWeeklyTrans_Orig
};
AutoHookMethod _regExamHardTrans{
    &_clsExamScreenView, "PlayHardTransitionTween", 1, ExamScreenView_PlayHardTrans_Hook,
    &ExamScreenView_PlayHardTrans_Orig
};
AutoHookMethod _regMemGenSetData{
    &_clsMemGenBgView, "SetData", 3, MemGenBgView_SetData_Hook, &MemGenBgView_SetData_Orig
};
AutoHookMethod _regMemGenPlayAnim{
    &_clsMemGenBgView, "PlayAnimation", 0, MemGenBgView_PlayAnimation_Hook, &MemGenBgView_PlayAnimation_Orig
};
AutoHookMethod _regSelectMemGenPlayAnim{
    &_clsSelectMemGenBg, "PlayAnimation", 0, SelectMemGenBg_PlayAnimation_Hook, &SelectMemGenBg_PlayAnimation_Orig
};
AutoHookMethod _regGashaSupportPlayAsync{
    &_clsGashaSupportAnim, "PlayAnimationAsync", 1, GashaSupportAnim_PlayAsync_Hook, &GashaSupportAnim_PlayAsync_Orig
};

// ==================== Implementation & Slices ====================

// -------------------- Exam & Weekly Transitions --------------------

void ApplyExamTransitionLayout(void* view) {
    void* rootTransform = unity::GetComponentTransform(view);
    void* hardRoot = unity::FindChild(rootTransform, L"HardRoot");
    if (!hardRoot) return;

    const float canvasWidth = LandscapeAnim::ComputeCanvasLogicalWidth(rootTransform);
    const float targetWidth = LandscapeAnim::ShouldAdaptLandscape()
        ? std::max(kExamHardBgBaseWidth, canvasWidth + LandscapeAnim::kBackdropEdgePadding)
        : kExamHardBgBaseWidth;
    // OpenTransitionExamHardAnimation binds ScaleTrack to Bg and WhiteBg; widen via sizeDelta.x instead.
    LandscapeAnim::SetSizeDeltaX(unity::FindChild(hardRoot, L"WhiteBg"), targetWidth, L"ExamTransition/WhiteBg");
    LandscapeAnim::SetSizeDeltaX(unity::FindChild(hardRoot, L"Bg"), targetWidth, L"ExamTransition/Bg");
}

// Campus.InGame.ExamTransition.PlayNormalExamAsync
LandscapeAnim::UniTaskStub* ExamTransition_PlayNormal_Hook(
    LandscapeAnim::UniTaskStub* ret, void* self, bool isSpExam, void* cancelToken, const MethodInfo* method
) {
    ExamTransition_PlayNormal_Orig(ret, self, isSpExam, cancelToken, method);
    ApplyExamTransitionLayout(self);
    return ret;
}

// Campus.InGame.ExamTransition.PlayHardExamAsync
LandscapeAnim::UniTaskStub* ExamTransition_PlayHard_Hook(
    LandscapeAnim::UniTaskStub* ret, void* self, int type, void* cancelToken, const MethodInfo* method
) {
    ExamTransition_PlayHard_Orig(ret, self, type, cancelToken, method);
    ApplyExamTransitionLayout(self);
    return ret;
}

void ApplyRectBarsTransitionScale(void* titanPlayer, const wchar_t* tag) {
    void* transTransform = unity::GetComponentTransform(titanPlayer);
    if (void* images = unity::FindChild(transTransform, L"Images")) {
        const float targetScaleX = LandscapeAnim::ShouldAdaptLandscape()
            ? std::max(State::GetPhysAspect() / LandscapeAnim::kPortraitContentAspect, 1.0f)
            : 1.0f;
        LandscapeAnim::SetScaleX(images, targetScaleX, tag);
    }
}

// Campus.InGame.Produce.ProduceScenePresenter.PlayExamWeeklyTransitionAsync
LandscapeAnim::UniTaskStub* ProduceScenePresenter_PlayWeeklyTrans_Hook(
    LandscapeAnim::UniTaskStub* ret, void* self, bool visible, void* characterColor, void* cancelToken,
    const MethodInfo* method
) {
    if (void* view = _offProduceSceneView.Ref(self)) {
        ApplyRectBarsTransitionScale(_offWeeklyTransPlayer.Ref(view), L"ExamWeeklyTransition/Images");
    }

    return ProduceScenePresenter_PlayWeeklyTrans_Orig(ret, self, visible, characterColor, cancelToken, method);
}

// Campus.InGame.Exam.ExamScreenView.PlayHardTransitionTween
void* ExamScreenView_PlayHardTrans_Hook(void* self, bool isIn, const MethodInfo* method) {
    ApplyRectBarsTransitionScale(_offHardTransPlayer.Ref(self), L"ExamHardTransition/Images");
    return ExamScreenView_PlayHardTrans_Orig(self, isIn, method);
}

// -------------------- Memory Generation Background Effects & Gasha SSR --------------------

void ApplyMemGenBackgroundLayout(void* component, bool includeGradient) {
    void* rootTransform = unity::GetComponentTransform(component);
    const bool adaptLandscape = LandscapeAnim::ShouldAdaptLandscape();
    // Host MemoryCreate / MemoryInherit canvases use 1080x1920 Expand (width = 1920 * aspect = 3413..4512 px).
    const float expandWidth = LandscapeAnim::kPortraitLogicalHeight * std::max(State::GetPhysAspect(), 1.0f);
    const float targetWidth = adaptLandscape
        ? std::max(kMemGenBgBaseWidth, expandWidth + LandscapeAnim::kBackdropEdgePadding)
        : kMemGenBgBaseWidth;
    LandscapeAnim::SetSizeDeltaX(unity::FindChild(rootTransform, L"bg"), targetWidth, L"MemGen/bg");
    if (includeGradient) {
        LandscapeAnim::SetSizeDeltaX(
            unity::FindChild(rootTransform, L"gradient"), targetWidth, L"SelectMemGen/gradient"
        );
    }

    // Keep default 1.0 scale here: host MemoryCreate/MemoryInherit canvases use 1080x1920 Expand, not 1920x1080.
    void* decoPattern = unity::FindDescendant(rootTransform, {L"bg_pattern", L"AdvLoadingDecoPattern"});
    LandscapeAnim::ExtendAdvLoadingDecoPattern(decoPattern, adaptLandscape);
}

// Campus.InGame.Produce.MemoryGenerationBackGroundEffectView.SetData
void MemGenBgView_SetData_Hook(void* self, void* characterId, bool isTrueEnd, bool isHif, const MethodInfo* method) {
    MemGenBgView_SetData_Orig(self, characterId, isTrueEnd, isHif, method);
    ApplyMemGenBackgroundLayout(self, false);
}

// Campus.InGame.Produce.MemoryGenerationBackGroundEffectView.PlayAnimation
void MemGenBgView_PlayAnimation_Hook(void* self, const MethodInfo* method) {
    MemGenBgView_PlayAnimation_Orig(self, method);
    ApplyMemGenBackgroundLayout(self, false);
}

// Campus.InGame.Produce.SelectionMemoryGenBackgroundAnimation.PlayAnimation
void SelectMemGenBg_PlayAnimation_Hook(void* self, const MethodInfo* method) {
    SelectMemGenBg_PlayAnimation_Orig(self, method);
    ApplyMemGenBackgroundLayout(self, true);
}

// Campus.OutGame.GashaSupportCardAnimationPresenter.PlayAnimationAsync
LandscapeAnim::UniTaskStub* GashaSupportAnim_PlayAsync_Hook(
    LandscapeAnim::UniTaskStub* ret, void* self, void* cancelToken, const MethodInfo* method
) {
    void* rootTransform = unity::GetComponentTransform(self);
    void* decoPattern = unity::FindDescendant(
        rootTransform, {L"Root", L"Ssr", L"SupportCardGetSSR", L"Canvas", L"Ratio", L"AdvLoadingDecoPattern"}
    );
    LandscapeAnim::ExtendAdvLoadingDecoPattern(decoPattern, LandscapeAnim::ShouldAdaptLandscape());

    return GashaSupportAnim_PlayAsync_Orig(ret, self, cancelToken, method);
}

} // namespace
