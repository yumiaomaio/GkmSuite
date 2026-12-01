/**
 * @file common_loading.cpp
 * @brief Landscape layout and scale adaptation for standard, Produce, Live, and Common LoadingViewBase screens.
 *
 * Key Mechanisms:
 * - Uniform Lifecycle Hooks: Hooks each concrete `OnShowAsync` entry via `LoadingOnShowHook<ApplyFn>` since
 *   `LoadingManager._ShowAsync` activates the view without passing through `LoadingViewBase.SetActive`.
 * - Shared Building Blocks: Composes `ExtendAdvLoadingDecoPattern`, `ApplyHifGradientUltrawide`,
 *   `ExpandOutRootBars`, and `ScaleContentAreaToFitHeight` while leaving Timeline-bound child tracks untouched.
 */

#include "core/hook_registry.hpp"
#include "il2cpp/unity/transform.hpp"
#include "landscape/anim/anim_utils.hpp"

#include <algorithm>

namespace {

// ==================== Constants & Types ====================
constexpr float kAdvSupportCardScale = 0.78f;
constexpr float kAdvIdolCardScale = 0.72f;
constexpr float kAdvHifStarScale = 0.72f;
constexpr float kAdvContentAreaScale = 0.56f;
constexpr float kAuditionSelectMaskHeight = 2337.2f;
constexpr float kAuditionSelectBackScaleX = 1.40f;
constexpr float kLiveLightBaseWidth = 2500.0f;

// ==================== IL2CPP Metadata Reflection ====================
il2cpp::AutoClass _clsProduceLoading{"ProduceLoading", "Campus.InGame", "Assembly-CSharp"};
il2cpp::AutoClass _clsExamLoadingView{"ExamLoadingView", "Campus.Common", "Assembly-CSharp"};
il2cpp::AutoClass _clsRefineLoadingView{"RefineLoadingView", "Campus.Common", "Assembly-CSharp"};
il2cpp::AutoClass _clsAuditionSelectLoading{"ProduceAuditionSelectLoadingView", "Campus.Common", "Assembly-CSharp"};
il2cpp::AutoClass _clsLiveTransLoading{"LiveTransitionLoading", "Campus.InGame", "Assembly-CSharp"};
il2cpp::AutoClass _clsLiveLoading{"LiveLoading", "Campus.InGame", "Assembly-CSharp"};
il2cpp::AutoClass _clsMovieLoadingView{"MovieLoadingView", "Campus.Common", "Assembly-CSharp"};
il2cpp::AutoClass _clsAdvLoadingView{"AdvLoadingView", "Campus.Common", "Assembly-CSharp"};
il2cpp::AutoClass _clsTourLoadingView{"TourLoadingView", "Campus.Common", "Assembly-CSharp"};
il2cpp::AutoClass _clsAngyaLoadingView{"AngyaLoadingView", "Campus.Common", "Assembly-CSharp"};
il2cpp::AutoClass _clsSimpleLoadingView{"SimpleLoadingView", "Campus.Common", "Assembly-CSharp"};

// ==================== Hook Declarations & Orig ====================
void ApplyProduceLoadingLayout(void* view, void* rootTransform, bool adaptLandscape);
void ApplyExamLoadingLayout(void* view, void* rootTransform, bool adaptLandscape);
void ApplyRefineLoadingLayout(void* view, void* rootTransform, bool adaptLandscape);
void ApplyAuditionSelectLoadingLayout(void* view, void* rootTransform, bool adaptLandscape);
void ApplyLiveTransitionLoadingLayout(void* view, void* rootTransform, bool adaptLandscape);
void ApplyLiveLoadingLayout(void* view, void* rootTransform, bool adaptLandscape);
void ApplyMovieLoadingLayout(void* view, void* rootTransform, bool adaptLandscape);
void ApplyAdvLoadingLayout(void* view, void* rootTransform, bool adaptLandscape);
void ApplyTourLoadingLayout(void* view, void* rootTransform, bool adaptLandscape);
void ApplyAngyaLoadingLayout(void* view, void* rootTransform, bool adaptLandscape);
void ApplySimpleLoadingLayout(void* view, void* rootTransform, bool adaptLandscape);

using ProduceLoadingHook = LandscapeAnim::LoadingOnShowHook<ApplyProduceLoadingLayout>;
using ExamLoadingHook = LandscapeAnim::LoadingOnShowHook<ApplyExamLoadingLayout>;
using RefineLoadingHook = LandscapeAnim::LoadingOnShowHook<ApplyRefineLoadingLayout>;
using AuditionSelectHook = LandscapeAnim::LoadingOnShowHook<ApplyAuditionSelectLoadingLayout>;
using LiveTransLoadingHook = LandscapeAnim::LoadingOnShowHook<ApplyLiveTransitionLoadingLayout>;
using LiveLoadingHook = LandscapeAnim::LoadingOnShowHook<ApplyLiveLoadingLayout>;
using MovieLoadingHook = LandscapeAnim::LoadingOnShowHook<ApplyMovieLoadingLayout>;
using AdvLoadingHook = LandscapeAnim::LoadingOnShowHook<ApplyAdvLoadingLayout>;
using TourLoadingHook = LandscapeAnim::LoadingOnShowHook<ApplyTourLoadingLayout>;
using AngyaLoadingHook = LandscapeAnim::LoadingOnShowHook<ApplyAngyaLoadingLayout>;
using SimpleLoadingHook = LandscapeAnim::LoadingOnShowHook<ApplySimpleLoadingLayout>;

// ==================== Auto Registration ====================
AutoHookMethod _regProduceLoadingShow{
    &_clsProduceLoading, "OnShowAsync", 2, ProduceLoadingHook::Detour, &ProduceLoadingHook::Orig
};
AutoHookMethod _regExamLoadingShow{
    &_clsExamLoadingView, "OnShowAsync", 2, ExamLoadingHook::Detour, &ExamLoadingHook::Orig
};
AutoHookMethod _regRefineLoadingShow{
    &_clsRefineLoadingView, "OnShowAsync", 2, RefineLoadingHook::Detour, &RefineLoadingHook::Orig
};
AutoHookMethod _regAuditionSelectShow{
    &_clsAuditionSelectLoading, "OnShowAsync", 2, AuditionSelectHook::Detour, &AuditionSelectHook::Orig
};
AutoHookMethod _regLiveTransLoadingShow{
    &_clsLiveTransLoading, "OnShowAsync", 2, LiveTransLoadingHook::Detour, &LiveTransLoadingHook::Orig
};
AutoHookMethod _regLiveLoadingShow{&_clsLiveLoading, "OnShowAsync", 2, LiveLoadingHook::Detour, &LiveLoadingHook::Orig};
AutoHookMethod _regMovieLoadingShow{
    &_clsMovieLoadingView, "OnShowAsync", 2, MovieLoadingHook::Detour, &MovieLoadingHook::Orig
};
AutoHookMethod _regAdvLoadingShow{&_clsAdvLoadingView, "OnShowAsync", 2, AdvLoadingHook::Detour, &AdvLoadingHook::Orig};
AutoHookMethod _regTourLoadingShow{
    &_clsTourLoadingView, "OnShowAsync", 2, TourLoadingHook::Detour, &TourLoadingHook::Orig
};
AutoHookMethod _regAngyaLoadingShow{
    &_clsAngyaLoadingView, "OnShowAsync", 2, AngyaLoadingHook::Detour, &AngyaLoadingHook::Orig
};
AutoHookMethod _regSimpleLoadingShow{
    &_clsSimpleLoadingView, "OnShowAsync", 2, SimpleLoadingHook::Detour, &SimpleLoadingHook::Orig
};

// ==================== Implementation & Slices ====================

// -------------------- Produce & Exam / Refine Views --------------------

void ApplyProduceLoadingLayout(void* /*view*/, void* rootTransform, bool adaptLandscape) {
    void* rootNode = unity::FindChild(rootTransform, L"Root");
    if (!rootNode) return;

    const float canvasAspect = LandscapeAnim::ComputeCanvasAspect(rootTransform);
    LandscapeAnim::ApplyHifGradientUltrawide(
        unity::FindDescendant(rootNode, {L"BackgroundRoot", L"BgRoot", L"GradientRoot", L"LoadingBackgroundColorView"}),
        canvasAspect, adaptLandscape, L"ProduceLoading/HifGradientRoot"
    );
    LandscapeAnim::ExtendAdvLoadingDecoPattern(
        unity::FindDescendant(rootNode, {L"BackgroundRoot", L"Deco", L"DecoPatternsRoot", L"AdvLoadingDecoPattern"}),
        adaptLandscape
    );
    LandscapeAnim::SetUniformScale(
        unity::FindChild(rootNode, L"UpperRoot"), adaptLandscape ? LandscapeAnim::kPortraitToLandscapeScale : 1.0f,
        L"ProduceLoading/UpperRoot"
    );
}

void ApplyExamLoadingLayout(void* /*view*/, void* rootTransform, bool adaptLandscape) {
    void* rootNode = unity::FindChild(rootTransform, L"Root");
    if (!rootNode) return;

    const float canvasAspect = LandscapeAnim::ComputeCanvasAspect(rootTransform);
    const float canvasWidth = LandscapeAnim::kLogicalCanvasHeight * canvasAspect;

    if (void* showNode = unity::FindChild(rootNode, L"Show")) {
        LandscapeAnim::ApplyHifGradientUltrawide(
            unity::FindDescendant(showNode, {L"GradientRoot", L"LoadingBackgroundColorView"}), canvasAspect,
            adaptLandscape, L"ExamLoading/HifGradientRoot"
        );
        LandscapeAnim::ExtendAdvLoadingDecoPattern(
            unity::FindDescendant(showNode, {L"Deco", L"AdvLoadingDecoPattern"}), adaptLandscape
        );
        LandscapeAnim::SetUniformScale(
            unity::FindChild(showNode, L"ContentArea"),
            adaptLandscape ? LandscapeAnim::kPortraitToLandscapeScale : 1.0f, L"ExamLoading/ContentArea"
        );
    }

    // ExamLoadingAnimation drives ScaleTrack on White1/Gradient/White2 and AnchorMaxTrack on Root.
    LandscapeAnim::ExpandOutRootBars(
        unity::FindChild(rootNode, L"OutRoot"), canvasWidth, adaptLandscape, L"ExamLoading/OutBar"
    );
}

void ApplyRefineLoadingLayout(void* /*view*/, void* rootTransform, bool adaptLandscape) {
    const float canvasWidth = LandscapeAnim::ComputeCanvasLogicalWidth(rootTransform);
    LandscapeAnim::SetUniformScale(
        unity::FindDescendant(rootTransform, {L"CanvasGroup", L"UIContentArea"}),
        adaptLandscape ? LandscapeAnim::kPortraitToLandscapeScale : 1.0f, L"RefineLoading/UIContentArea"
    );
    LandscapeAnim::ExpandOutRootBars(
        unity::FindChild(rootTransform, L"OutRoot"), canvasWidth, adaptLandscape, L"RefineLoading/OutBar"
    );
}

void ApplyAuditionSelectLoadingLayout(void* /*view*/, void* rootTransform, bool adaptLandscape) {
    void* uiContentArea = unity::FindChild(rootTransform, L"UIContentArea");
    if (!uiContentArea) return;

    void* maskGroupRoot = unity::FindChild(uiContentArea, L"MaskGroupRoot");
    const float contentScale = LandscapeAnim::ScaleContentAreaToFitHeight(
        maskGroupRoot, uiContentArea, adaptLandscape, kAuditionSelectMaskHeight,
        L"ProduceAuditionSelectLoading/UIContentArea"
    );

    if (void* baseWhite = unity::FindDescendant(maskGroupRoot, {L"MaskGroupBack", L"BaseWhite"})) {
        const float canvasWidth = LandscapeAnim::ComputeCanvasLogicalWidth(rootTransform);
        const float extraWidth = adaptLandscape
            ? std::max(
                  0.0f,
                  (canvasWidth / (contentScale * kAuditionSelectBackScaleX)) - LandscapeAnim::kPortraitLogicalWidth
              )
            : 0.0f;
        LandscapeAnim::SetSizeDeltaX(baseWhite, extraWidth, L"ProduceAuditionSelectLoading/BaseWhite");
    }
}

// -------------------- Live & Movie Views --------------------

void ApplyLiveTransitionLoadingLayout(void* /*view*/, void* rootTransform, bool adaptLandscape) {
    void* rootNode = unity::FindChild(rootTransform, L"Root");
    if (!rootNode) return;

    const float canvasAspect = LandscapeAnim::ComputeCanvasAspect(rootTransform);
    LandscapeAnim::ApplyHifGradientUltrawide(
        unity::FindDescendant(rootNode, {L"BgRoot", L"GradientRoot", L"LoadingBackgroundColorView"}), canvasAspect,
        adaptLandscape, L"LiveTransitionLoading/HifGradientRoot"
    );
    LandscapeAnim::ExtendAdvLoadingDecoPattern(
        unity::FindDescendant(rootNode, {L"Deco", L"DecoPatternsRoot", L"AdvLoadingDecoPattern"}), adaptLandscape
    );
}

void ApplyLiveLoadingLayout(void* /*view*/, void* rootTransform, bool adaptLandscape) {
    void* light = unity::FindDescendant(rootTransform, {L"Root", L"FrontCanvas", L"CenterSquare", L"Light"});
    if (!light) return;

    const float canvasWidth = LandscapeAnim::ComputeCanvasLogicalWidth(rootTransform);
    const float lightWidth = adaptLandscape
        ? std::max(kLiveLightBaseWidth, canvasWidth + LandscapeAnim::kBackdropEdgePadding)
        : kLiveLightBaseWidth;
    LandscapeAnim::SetSizeDeltaX(light, lightWidth, L"LiveLoading/Light");
}

void ApplyMovieLoadingLayout(void* /*view*/, void* rootTransform, bool adaptLandscape) {
    void* uiContentArea = unity::FindDescendant(rootTransform, {L"CanvasGroup", L"FrontCanvas", L"UIContentArea"});
    // Scale only LoadingProgress so full-screen WaitButton keeps covering the entire canvas.
    LandscapeAnim::ScaleContentAreaToFitHeight(
        uiContentArea, unity::FindChild(uiContentArea, L"LoadingProgress"), adaptLandscape,
        LandscapeAnim::kPortraitLogicalHeight, L"MovieLoading/LoadingProgress"
    );
}

// -------------------- ADV & Generic CanvasGroup Content Views --------------------

void ApplyAdvLoadingLayout(void* /*view*/, void* rootTransform, bool adaptLandscape) {
    void* rootNode = unity::FindChild(rootTransform, L"Root");
    if (!rootNode) return;

    const float canvasAspect = LandscapeAnim::ComputeCanvasAspect(rootTransform);
    LandscapeAnim::ApplyHifGradientUltrawide(
        unity::FindDescendant(rootNode, {L"BackgroundRoot", L"UpperRoot", L"LoadingBackgroundColorView"}), canvasAspect,
        adaptLandscape, L"AdvLoading/HifGradientRoot"
    );
    LandscapeAnim::ExtendAdvLoadingDecoPattern(
        unity::FindDescendant(rootNode, {L"BackgroundRoot", L"Deco", L"DecoPatternsRoot", L"AdvLoadingDecoPattern"}),
        adaptLandscape
    );

    // CardEvent and ProduceEvent Timelines only drive CanvasGroup alphas on these containers; child mask/image/star
    // transforms have Timeline scale and position tracks and must stay untouched.
    if (void* cardRoot = unity::FindChild(rootNode, L"Card")) {
        LandscapeAnim::SetUniformScale(
            unity::FindChild(cardRoot, L"SupportCard"), adaptLandscape ? kAdvSupportCardScale : 1.0f,
            L"AdvLoading/SupportCard"
        );
        LandscapeAnim::SetUniformScale(
            unity::FindChild(cardRoot, L"IdolCard"), adaptLandscape ? kAdvIdolCardScale : 1.0f, L"AdvLoading/IdolCard"
        );
    }
    LandscapeAnim::SetUniformScale(
        unity::FindChild(rootNode, L"Hif"), adaptLandscape ? kAdvHifStarScale : 1.0f, L"AdvLoading/HifStarRoot"
    );
    LandscapeAnim::SetUniformScale(
        unity::FindChild(rootNode, L"ContentArea"), adaptLandscape ? kAdvContentAreaScale : 1.0f,
        L"AdvLoading/ContentArea"
    );
}

void ApplyStandardContentAreaLayout(void* rootTransform, bool adaptLandscape, const wchar_t* tag) {
    void* uiContentArea = unity::FindDescendant(rootTransform, {L"CanvasGroup", L"UIContentArea"});
    LandscapeAnim::ScaleContentAreaToFitHeight(
        uiContentArea, uiContentArea, adaptLandscape, LandscapeAnim::kPortraitLogicalHeight, tag
    );
}

void ApplyTourLoadingLayout(void* /*view*/, void* rootTransform, bool adaptLandscape) {
    ApplyStandardContentAreaLayout(rootTransform, adaptLandscape, L"TourLoading/UIContentArea");
}

void ApplyAngyaLoadingLayout(void* /*view*/, void* rootTransform, bool adaptLandscape) {
    ApplyStandardContentAreaLayout(rootTransform, adaptLandscape, L"AngyaLoading/UIContentArea");
}

void ApplySimpleLoadingLayout(void* /*view*/, void* rootTransform, bool adaptLandscape) {
    ApplyStandardContentAreaLayout(rootTransform, adaptLandscape, L"SimpleLoading/UIContentArea");
}

} // namespace
