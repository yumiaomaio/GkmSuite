/**
 * @file common_loading.cpp
 * @brief Landscape layout and scale adaptation for standard, Produce, Live, and Common LoadingViewBase screens.
 *
 * Key Mechanisms:
 * - Uniform Lifecycle Hooks: Hooks each concrete `OnShowAsync` entry via `LoadingOnShowHook<ApplyFn>` since
 *   `LoadingManager._ShowAsync` activates the view without passing through `LoadingViewBase.SetActive`.
 * - Shared Refine Background Hook: Hooks `RefineScheduleCommonBackground.SetAsync` so `RefineLoading` as well as
 *   non-loading Refine screens (`RefinePrepareWindow`, `RefineResultAnnouncementScreen`,
 *   `RefineScheduleStartOverlay`) share the same `Root` `AspectRatioFitter` adaptation.
 * - Corner UIContentArea Expansion: Widens `UIContentArea._maxAspect` on `SimpleLoading` / `TourLoading` /
 *   `AngyaLoading` / `RefineLoading` so corner-anchored elements (SD icon, progress gauge, star badge) sit at
 *   the true landscape edges while center content remains unstretched.
 */

#include "core/hook_registry.hpp"
#include "core/util/log.hpp"
#include "il2cpp/unity/object.hpp"
#include "il2cpp/unity/rect_transform.hpp"
#include "il2cpp/unity/transform.hpp"
#include "landscape/anim/anim_utils.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string_view>

namespace {

// ==================== Constants & Types ====================
constexpr float kAdvSupportCardScale = 0.78f;
constexpr float kAdvIdolCardScale = 0.72f;
constexpr float kAdvHifStarScale = 0.72f;
constexpr float kAuditionSelectMaskHeight = 2337.2f;
constexpr float kAuditionSelectBackScaleX = 1.40f;
constexpr float kLiveLightBaseWidth = 2500.0f;
constexpr float kDefaultContentAreaMaxAspect = 0.8f;
constexpr float kSimpleDecoColumnWidth = 1080.0f;
constexpr int32_t kTitanAutoPlayOnEnableKillOnDisable = 3;

struct SimpleDecoColSpec {
    std::wstring_view cloneName;
    const char* cloneNameUtf8;
    float anchoredX;
};

using AspectRatioGetter_t = float (*)(void* self, const MethodInfo* method);
using AspectRatioSetter_t = void (*)(void* self, float value, const MethodInfo* method);
using TitanPlay_t = void* (*)(void* self, il2cpp::String* groupName, const MethodInfo* method);
using ColorSetter_t = void (*)(void* self, const unity::Color* value, const MethodInfo* method);
using BoolSetter_t = void (*)(void* self, bool value, const MethodInfo* method);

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
il2cpp::AutoClass _clsRefineCommonBg{"RefineScheduleCommonBackground", "Campus.InGame.Refine", "Assembly-CSharp"};

il2cpp::AutoClass _clsAspectRatioFitter{"AspectRatioFitter", "UnityEngine.UI", "UnityEngine.UI"};
il2cpp::AutoClass _clsUIContentArea{"UIContentArea", "Qua.UI", "quaunity-ui.Runtime"};
il2cpp::AutoClass _clsTitanPlayer{"TitanPlayer", "Titan", "Titan.Runtime"};
il2cpp::AutoClass _clsHierarchyColorMultiplier{"HierarchyColorMultiplier", "Campus.Common", "Assembly-CSharp"};

il2cpp::AutoMethod<AspectRatioGetter_t> _fnGetAspectRatio{&_clsAspectRatioFitter, "get_aspectRatio", 0};
il2cpp::AutoMethod<AspectRatioSetter_t> _fnSetAspectRatio{&_clsAspectRatioFitter, "set_aspectRatio", {"System.Single"}};
il2cpp::AutoMethod<AspectRatioGetter_t> _fnGetContentAreaMaxAspect{&_clsUIContentArea, "get_MaxAspect", 0};
il2cpp::AutoMethod<AspectRatioSetter_t> _fnSetContentAreaMaxAspect{
    &_clsUIContentArea, "set_MaxAspect", {"System.Single"}
};
il2cpp::AutoMethod<TitanPlay_t> _fnTitanPlay{&_clsTitanPlayer, "Play", {"System.String"}};
il2cpp::AutoField _offTitanLoopCount{&_clsTitanPlayer, "_loopCount"};
il2cpp::AutoField _offTitanAutoType{&_clsTitanPlayer, "_autoType"};

il2cpp::AutoField _offColorMultBaseColor{&_clsHierarchyColorMultiplier, "_baseColor"};
il2cpp::AutoField _offColorMultMultiplyColor{&_clsHierarchyColorMultiplier, "_multiplyColor"};
il2cpp::AutoField _offColorMultEnable{&_clsHierarchyColorMultiplier, "_enable"};
il2cpp::AutoMethod<ColorSetter_t> _fnSetColorMultBaseColor{
    &_clsHierarchyColorMultiplier, "set_BaseColor", {"UnityEngine.Color"}
};
il2cpp::AutoMethod<ColorSetter_t> _fnSetColorMultMultiplyColor{
    &_clsHierarchyColorMultiplier, "set_MultiplyColor", {"UnityEngine.Color"}
};
il2cpp::AutoMethod<BoolSetter_t> _fnSetColorMultEnable{
    &_clsHierarchyColorMultiplier, "SetEnable", {"System.Boolean"}
};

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

LandscapeAnim::UniTaskStub* RefineCommonBg_SetAsync_Hook(
    LandscapeAnim::UniTaskStub* ret, void* self, void* cancelToken, const MethodInfo* method
);
decltype(&RefineCommonBg_SetAsync_Hook) RefineCommonBg_SetAsync_Orig = nullptr;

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
AutoHookMethod _regRefineCommonBgSetAsync{
    &_clsRefineCommonBg, "SetAsync", 1, RefineCommonBg_SetAsync_Hook, &RefineCommonBg_SetAsync_Orig
};

// ==================== Implementation & Slices ====================

// -------------------- Shared Loading Background & ContentArea Helpers --------------------

void ExpandContentAreaAspect(void* contentAreaTransform, float canvasAspect, bool adaptLandscape, const wchar_t* tag) {
    if (!contentAreaTransform) return;

    void* go = unity::GetGameObject(contentAreaTransform);
    if (void* area = unity::GetComponent(go, &_clsUIContentArea)) {
        const float targetMax =
            adaptLandscape ? std::max(canvasAspect, kDefaultContentAreaMaxAspect) : kDefaultContentAreaMaxAspect;
        const float currentMax = _fnGetContentAreaMaxAspect(area, nullptr);
        if (std::abs(currentMax - targetMax) >= LandscapeAnim::kScaleEpsilon) {
            _fnSetContentAreaMaxAspect(area, targetMax, nullptr);
            if (tag) {
                log_write<kVerboseLog>(L"[anim] {} maxAspect {:.3f} -> {:.3f}\n", tag, currentMax, targetMax);
            }
        }
    }
    LandscapeAnim::SetUniformScale(contentAreaTransform, 1.0f, tag);
}

void ApplyRefineCommonBackgroundAspect(void* refineBgTransform, bool adaptLandscape) {
    if (!refineBgTransform) return;
    void* rootChild = unity::FindChild(refineBgTransform, L"Root");
    void* fitter = unity::GetComponent(unity::GetGameObject(rootChild), &_clsAspectRatioFitter);
    if (!fitter) return;

    const float targetAspect = adaptLandscape ? LandscapeAnim::ComputeCanvasAspect(refineBgTransform)
                                              : LandscapeAnim::kPortraitToLandscapeScale;
    const float currentAspect = _fnGetAspectRatio(fitter, nullptr);
    if (std::abs(currentAspect - targetAspect) < LandscapeAnim::kScaleEpsilon) return;

    _fnSetAspectRatio(fitter, targetAspect, nullptr);
    log_write<kVerboseLog>(
        L"[anim] RefineScheduleCommonBackground/Root aspectRatio {:.3f} -> {:.3f}\n", currentAspect, targetAspect
    );
}

void AdaptSimpleDecoBackground(
    void* backgroundRoot, bool adaptLandscape, float landscapeScale = LandscapeAnim::kLandscapeDecoScale
) {
    if (!backgroundRoot) return;

    void* scaleRoot = unity::FindChild(backgroundRoot, L"GkmDecoScaleRoot");
    void* decoBgRoot = scaleRoot ? unity::FindChild(scaleRoot, L"DecoBackgroundRoot")
                                 : unity::FindChild(backgroundRoot, L"DecoBackgroundRoot");
    if (!decoBgRoot) return;

    if (!scaleRoot) {
        if (!adaptLandscape || landscapeScale >= 0.999f) return;

        const int siblingIdx = unity::GetSiblingIndex(decoBgRoot);
        void* go = unity::CreateGameObject("GkmDecoScaleRoot");
        if (!go) return;
        scaleRoot = unity::AddComponent(go, &unity::classes::RectTransform);
        if (!scaleRoot) return;

        // Top-left point anchor keeps DecoBackground's (0,1) origin and (-1080,+1080) scroll period exact.
        unity::SetParent(scaleRoot, backgroundRoot, false);
        unity::SetSiblingIndex(scaleRoot, siblingIdx);
        unity::SetAnchorMin(scaleRoot, unity::Vector2{0.0f, 1.0f});
        unity::SetAnchorMax(scaleRoot, unity::Vector2{0.0f, 1.0f});
        unity::SetPivot(scaleRoot, unity::Vector2{0.0f, 1.0f});
        unity::SetSizeDelta(scaleRoot, unity::Vector2{0.0f, 0.0f});
        unity::SetAnchoredPosition(scaleRoot, unity::Vector2{0.0f, 0.0f});
        unity::SetParent(decoBgRoot, scaleRoot, false);
    }

    LandscapeAnim::SetUniformScale(scaleRoot, adaptLandscape ? landscapeScale : 1.0f, L"SimpleDecoBg/GkmDecoScaleRoot");

    void* sourceGo = unity::GetGameObject(unity::FindChild(decoBgRoot, L"DecoBackground"));
    void* sourceColorMult = unity::GetComponent(sourceGo, &_clsHierarchyColorMultiplier);

    constexpr SimpleDecoColSpec kExtraCols[] = {
        {L"GkmExtraDecoBg3", "GkmExtraDecoBg3", 3.0f * kSimpleDecoColumnWidth},
        {L"GkmExtraDecoBg4", "GkmExtraDecoBg4", 4.0f * kSimpleDecoColumnWidth},
    };
    for (const auto& spec : kExtraCols) {
        void* colTransform = unity::FindChild(decoBgRoot, spec.cloneName);
        bool created = false;
        if (!colTransform) {
            if (!adaptLandscape || !sourceGo) continue;
            void* clonedGo = unity::Instantiate(sourceGo);
            if (!clonedGo) continue;

            unity::SetName(clonedGo, spec.cloneNameUtf8);
            colTransform = unity::GetGameObjectTransform(clonedGo);
            if (!colTransform) continue;

            unity::SetParent(colTransform, decoBgRoot, false);
            unity::SetAnchoredPosition(colTransform, unity::Vector2{spec.anchoredX, 0.0f});
            if (void* titan = unity::GetComponent(clonedGo, &_clsTitanPlayer)) {
                _offTitanLoopCount.Write<int32_t>(titan, -1);
                _offTitanAutoType.Write<int32_t>(titan, kTitanAutoPlayOnEnableKillOnDisable);
            }
            created = true;
        }

        void* colGo = unity::GetGameObject(colTransform);
        unity::SetGameObjectActive(colGo, adaptLandscape);

        if (adaptLandscape) {
            if (created) {
                if (void* titan = unity::GetComponent(colGo, &_clsTitanPlayer)) {
                    _fnTitanPlay(titan, nullptr, nullptr);
                }
            }
            if (sourceColorMult) {
                if (void* dstColorMult = unity::GetComponent(colGo, &_clsHierarchyColorMultiplier)) {
                    const unity::Color baseColor = _offColorMultBaseColor.Read<unity::Color>(sourceColorMult);
                    const unity::Color multColor = _offColorMultMultiplyColor.Read<unity::Color>(sourceColorMult);
                    const bool enabled = _offColorMultEnable.Read<bool>(sourceColorMult);
                    _fnSetColorMultEnable(dstColorMult, enabled, nullptr);
                    _fnSetColorMultBaseColor(dstColorMult, &baseColor, nullptr);
                    _fnSetColorMultMultiplyColor(dstColorMult, &multColor, nullptr);
                }
            }
        }
    }
}

// -------------------- Produce & Exam / Refine Views --------------------

void ApplyProduceLoadingLayout(void* /*view*/, void* rootTransform, bool adaptLandscape) {
    void* rootNode = unity::FindChild(rootTransform, L"Root");
    if (!rootNode) return;

    const unity::Vector2 canvasSize = LandscapeAnim::ComputeCanvasLogicalSize(rootTransform);
    const float canvasAspect = canvasSize.x / canvasSize.y;
    LandscapeAnim::ApplyHifGradientUltrawide(
        unity::FindDescendant(rootNode, {L"BackgroundRoot", L"BgRoot", L"GradientRoot", L"LoadingBackgroundColorView"}),
        canvasAspect, adaptLandscape, L"ProduceLoading/HifGradientRoot"
    );
    LandscapeAnim::ExtendAdvLoadingDecoPattern(
        unity::FindDescendant(rootNode, {L"BackgroundRoot", L"Deco", L"DecoPatternsRoot", L"AdvLoadingDecoPattern"}),
        adaptLandscape, LandscapeAnim::kLandscapeDecoScale
    );
    void* upperRoot = unity::FindChild(rootNode, L"UpperRoot");
    LandscapeAnim::ScaleContentAreaToFitHeight(
        upperRoot, upperRoot, adaptLandscape, LandscapeAnim::kPortraitLogicalHeight, L"ProduceLoading/UpperRoot",
        canvasSize.y
    );
}

void ApplyExamLoadingLayout(void* /*view*/, void* rootTransform, bool adaptLandscape) {
    void* rootNode = unity::FindChild(rootTransform, L"Root");
    if (!rootNode) return;

    const unity::Vector2 canvasSize = LandscapeAnim::ComputeCanvasLogicalSize(rootTransform);
    const float canvasAspect = canvasSize.x / canvasSize.y;

    if (void* showNode = unity::FindChild(rootNode, L"Show")) {
        LandscapeAnim::ApplyHifGradientUltrawide(
            unity::FindDescendant(showNode, {L"GradientRoot", L"LoadingBackgroundColorView"}), canvasAspect,
            adaptLandscape, L"ExamLoading/HifGradientRoot"
        );
        LandscapeAnim::ExtendAdvLoadingDecoPattern(
            unity::FindDescendant(showNode, {L"Deco", L"AdvLoadingDecoPattern"}), adaptLandscape,
            LandscapeAnim::kLandscapeDecoScale
        );
        void* contentArea = unity::FindChild(showNode, L"ContentArea");
        LandscapeAnim::ScaleContentAreaToFitHeight(
            contentArea, contentArea, adaptLandscape, LandscapeAnim::kPortraitLogicalHeight, L"ExamLoading/ContentArea",
            canvasSize.y
        );
    }

    // ExamLoadingAnimation drives ScaleTrack on White1/Gradient/White2 and AnchorMaxTrack on Root.
    LandscapeAnim::ExpandOutRootBars(
        unity::FindChild(rootNode, L"OutRoot"), canvasSize, adaptLandscape, L"ExamLoading/OutBar"
    );
}

void ApplyRefineLoadingLayout(void* /*view*/, void* rootTransform, bool adaptLandscape) {
    const unity::Vector2 canvasSize = LandscapeAnim::ComputeCanvasLogicalSize(rootTransform);
    const float canvasAspect = canvasSize.x / canvasSize.y;
    ApplyRefineCommonBackgroundAspect(
        unity::FindDescendant(rootTransform, {L"CanvasGroup", L"Background", L"RefineScheduleCommonBackground"}),
        adaptLandscape
    );
    ExpandContentAreaAspect(
        unity::FindDescendant(rootTransform, {L"CanvasGroup", L"UIContentArea"}), canvasAspect, adaptLandscape,
        L"RefineLoading/UIContentArea"
    );
    LandscapeAnim::ExpandOutRootBars(
        unity::FindChild(rootTransform, L"OutRoot"), canvasSize, adaptLandscape, L"RefineLoading/OutBar"
    );
}

LandscapeAnim::UniTaskStub* RefineCommonBg_SetAsync_Hook(
    LandscapeAnim::UniTaskStub* ret, void* self, void* cancelToken, const MethodInfo* method
) {
    RefineCommonBg_SetAsync_Orig(ret, self, cancelToken, method);
    if (void* tr = unity::GetComponentTransform(self)) {
        ApplyRefineCommonBackgroundAspect(tr, LandscapeAnim::ShouldAdaptLandscape());
    }
    return ret;
}

void ApplyAuditionSelectLoadingLayout(void* /*view*/, void* rootTransform, bool adaptLandscape) {
    void* uiContentArea = unity::FindChild(rootTransform, L"UIContentArea");
    if (!uiContentArea) return;

    const unity::Vector2 canvasSize = LandscapeAnim::ComputeCanvasLogicalSize(rootTransform);
    void* maskGroupRoot = unity::FindChild(uiContentArea, L"MaskGroupRoot");
    const float contentScale = LandscapeAnim::ScaleContentAreaToFitHeight(
        maskGroupRoot, uiContentArea, adaptLandscape, kAuditionSelectMaskHeight,
        L"ProduceAuditionSelectLoading/UIContentArea", canvasSize.y
    );

    if (void* baseWhite = unity::FindDescendant(maskGroupRoot, {L"MaskGroupBack", L"BaseWhite"})) {
        const float extraWidth = adaptLandscape
            ? std::max(
                  0.0f,
                  (canvasSize.x / (contentScale * kAuditionSelectBackScaleX)) - LandscapeAnim::kPortraitLogicalWidth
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
        unity::FindDescendant(rootNode, {L"Deco", L"DecoPatternsRoot", L"AdvLoadingDecoPattern"}), adaptLandscape,
        LandscapeAnim::kLandscapeDecoScale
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
    const unity::Vector2 canvasSize = LandscapeAnim::ComputeCanvasLogicalSize(rootTransform);
    void* uiContentArea = unity::FindDescendant(rootTransform, {L"CanvasGroup", L"FrontCanvas", L"UIContentArea"});
    // Scale only LoadingProgress so full-screen WaitButton keeps covering the entire canvas.
    LandscapeAnim::ScaleContentAreaToFitHeight(
        uiContentArea, unity::FindChild(uiContentArea, L"LoadingProgress"), adaptLandscape,
        LandscapeAnim::kPortraitLogicalHeight, L"MovieLoading/LoadingProgress", canvasSize.y
    );
}

// -------------------- ADV & Generic CanvasGroup Content Views --------------------

void ApplyAdvLoadingLayout(void* /*view*/, void* rootTransform, bool adaptLandscape) {
    void* rootNode = unity::FindChild(rootTransform, L"Root");
    if (!rootNode) return;

    const unity::Vector2 canvasSize = LandscapeAnim::ComputeCanvasLogicalSize(rootTransform);
    const float canvasAspect = canvasSize.x / canvasSize.y;
    LandscapeAnim::ApplyHifGradientUltrawide(
        unity::FindDescendant(rootNode, {L"BackgroundRoot", L"UpperRoot", L"LoadingBackgroundColorView"}), canvasAspect,
        adaptLandscape, L"AdvLoading/HifGradientRoot"
    );
    LandscapeAnim::ExtendAdvLoadingDecoPattern(
        unity::FindDescendant(rootNode, {L"BackgroundRoot", L"Deco", L"DecoPatternsRoot", L"AdvLoadingDecoPattern"}),
        adaptLandscape, LandscapeAnim::kLandscapeDecoScale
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
    void* contentArea = unity::FindChild(rootNode, L"ContentArea");
    LandscapeAnim::ScaleContentAreaToFitHeight(
        contentArea, contentArea, adaptLandscape, LandscapeAnim::kPortraitLogicalHeight, L"AdvLoading/ContentArea",
        canvasSize.y
    );
}

void ApplyStandardContentAreaLayout(void* rootTransform, bool adaptLandscape, const wchar_t* tag) {
    const float canvasAspect = LandscapeAnim::ComputeCanvasAspect(rootTransform);
    AdaptSimpleDecoBackground(unity::FindDescendant(rootTransform, {L"CanvasGroup", L"Background"}), adaptLandscape);
    ExpandContentAreaAspect(
        unity::FindDescendant(rootTransform, {L"CanvasGroup", L"UIContentArea"}), canvasAspect, adaptLandscape, tag
    );
}

void ApplyTourLoadingLayout(void* /*view*/, void* rootTransform, bool adaptLandscape) {
    ApplyStandardContentAreaLayout(rootTransform, adaptLandscape, L"TourLoading/UIContentArea");
    ExpandContentAreaAspect(
        unity::FindDescendant(rootTransform, {L"CanvasGroup", L"UIContentArea", L"UpperRoot"}),
        LandscapeAnim::ComputeCanvasAspect(rootTransform), adaptLandscape, L"TourLoading/UpperRoot"
    );
}

void ApplyAngyaLoadingLayout(void* /*view*/, void* rootTransform, bool adaptLandscape) {
    ApplyStandardContentAreaLayout(rootTransform, adaptLandscape, L"AngyaLoading/UIContentArea");
    ExpandContentAreaAspect(
        unity::FindDescendant(rootTransform, {L"CanvasGroup", L"UIContentArea", L"UpperRoot"}),
        LandscapeAnim::ComputeCanvasAspect(rootTransform), adaptLandscape, L"AngyaLoading/UpperRoot"
    );
}

void ApplySimpleLoadingLayout(void* /*view*/, void* rootTransform, bool adaptLandscape) {
    ApplyStandardContentAreaLayout(rootTransform, adaptLandscape, L"SimpleLoading/UIContentArea");
}

} // namespace
