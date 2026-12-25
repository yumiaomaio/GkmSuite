/**
 * @file hif_loading.cpp
 * @brief Landscape layout and scale adaptation for HIF loading views, background grid adjuster, story, and release
 * overlays.
 *
 * Key Mechanisms:
 * - Stateless AdjustUi Interception: Hooks `HifBackgroundAdjustView.AdjustUi` to adapt `_posXImageCount`
 *   (`5` on 16:9, `7` on ultrawide > `2.2` aspect) and resolves owning `HifAuditionLoadingView` /
 *   `ProduceHifReleaseOverlayView` via `GetComponentInParent` without caching cross-frame raw pointers.
 * - Unbound Container Scaling: Scales outer containers (`UIContentRoot`, `LoadingMessageRoot`, Story `UIRoot`
 *   children) and widens `Bg` via `SetSizeDeltaX` so Timeline child animations remain intact.
 */

#include "core/hook_registry.hpp"
#include "core/util/log.hpp"
#include "il2cpp/unity/object.hpp"
#include "il2cpp/unity/transform.hpp"
#include "landscape/anim/anim_utils.hpp"

using LandscapeAnim::UniTaskStub;
using unity::Rect;

namespace {

// ==================== Constants & Types ====================
constexpr bool kLog = true;

constexpr float kAuditionContentScale = 0.75f;
constexpr float kHifCardScale = 0.72f;
constexpr float kMessageScale = 0.65f;
constexpr float kStoryContentScale = 0.85f;
constexpr float kStoryEffectBaseScale = 3.0f;
constexpr float kStoryBgExtraWidth = 2200.0f;
constexpr float kHifDecoUltrawideOffsetX = -1024.0f;
constexpr int kPortraitGridColumns = 3;
constexpr int kLandscapeGridColumns = 5;
constexpr int kUltrawideGridColumns = 7;

enum class StoryLayoutKind {
    Opening,
    End,
    BeforeFinalRelease,
};

// ==================== IL2CPP Metadata Reflection ====================
il2cpp::AutoClass _clsHifLoadingView{"HifLoadingView", "Campus.Common", "Assembly-CSharp"};
il2cpp::AutoClass _clsHifAuditionView{"HifAuditionLoadingView", "Campus.InGame", "Assembly-CSharp"};
il2cpp::AutoClass _clsHifBgAdjust{"HifBackgroundAdjustView", "Campus.Common", "Assembly-CSharp"};
il2cpp::AutoClass _clsHifOpeningView{"HifOpeningScheduleStoryView", "Campus.InGame", "Assembly-CSharp"};
il2cpp::AutoClass _clsHifEndView{"HifEndScheduleStoryView", "Campus.InGame", "Assembly-CSharp"};
il2cpp::AutoClass _clsBeforeHifFinalView{"BeforeHifFinalRoundReleaseOverlayView", "Campus.Common", "Assembly-CSharp"};
il2cpp::AutoClass _clsHifReleaseView{"ProduceHifReleaseOverlayView", "Campus.OutGame", "Assembly-CSharp"};

il2cpp::AutoField _offAdjustView{&_clsHifAuditionView, "_hifBackgroundAdjustView"};
il2cpp::AutoField _offHifLogoRoot{&_clsHifAuditionView, "_hifLogoRoot"};
il2cpp::AutoField _offReleaseAdjustView{&_clsHifReleaseView, "_hifBackgroundAdjustView"};
il2cpp::AutoField _offReleaseLogoRoot{&_clsHifReleaseView, "_logoRoot"};
il2cpp::AutoField _offParentRect{&_clsHifBgAdjust, "_parentRectTransform"};
il2cpp::AutoField _offPosXCount{&_clsHifBgAdjust, "_posXImageCount"};

// ==================== Hook Declarations & Orig ====================
void ApplyHifAuditionLayout(void* view, void* rootTransform, bool adaptLandscape);
void ApplyHifLoadingLayout(void* view, void* rootTransform, bool adaptLandscape);

using HifAuditionHook = LandscapeAnim::LoadingOnShowHook<ApplyHifAuditionLayout>;
using HifLoadingHook = LandscapeAnim::LoadingOnShowHook<ApplyHifLoadingLayout>;

void HifBgAdjust_AdjustUi_Hook(void* self, const MethodInfo* method);
decltype(&HifBgAdjust_AdjustUi_Hook) HifBgAdjust_AdjustUi_Orig = nullptr;

UniTaskStub* HifOpeningView_PlayAsync_Hook(UniTaskStub* ret, void* self, bool isFinalRound, void* cancelToken, const MethodInfo* method);
decltype(&HifOpeningView_PlayAsync_Hook) HifOpeningView_PlayAsync_Orig = nullptr;

UniTaskStub* HifEndView_PlayAsync_Hook(UniTaskStub* ret, void* self, bool isFinal, int count, void* cancelToken, const MethodInfo* method);
decltype(&HifEndView_PlayAsync_Hook) HifEndView_PlayAsync_Orig = nullptr;

UniTaskStub *BeforeHifFinalView_PlayInAsync_Hook(UniTaskStub *ret, void *self, void *cancelToken, const MethodInfo *method);
decltype(&BeforeHifFinalView_PlayInAsync_Hook) BeforeHifFinalView_PlayInAsync_Orig = nullptr;

UniTaskStub* HifReleaseView_ShowAsync_Hook(
    UniTaskStub* ret, void* self, void* screenAction, void* cancelToken, const MethodInfo* method
);
decltype(&HifReleaseView_ShowAsync_Hook) HifReleaseView_ShowAsync_Orig = nullptr;

// ==================== Auto Registration ====================
AutoHookMethod _regHifAuditionShow{&_clsHifAuditionView, "OnShowAsync", 2, HifAuditionHook::Detour, &HifAuditionHook::Orig};
AutoHookMethod _regHifLoadingShow{&_clsHifLoadingView, "OnShowAsync", 2, HifLoadingHook::Detour, &HifLoadingHook::Orig};
AutoHookMethod _regAdjustUi{&_clsHifBgAdjust, "AdjustUi", 0, HifBgAdjust_AdjustUi_Hook, &HifBgAdjust_AdjustUi_Orig};
AutoHookMethod _regEndPlayAsync{&_clsHifEndView, "PlayAsync", 3, HifEndView_PlayAsync_Hook, &HifEndView_PlayAsync_Orig};
AutoHookMethod _regOpeningPlayAsync{
    &_clsHifOpeningView, "PlayAsync", 2, HifOpeningView_PlayAsync_Hook, &HifOpeningView_PlayAsync_Orig
};
AutoHookMethod _regBeforeFinalPlayIn{
    &_clsBeforeHifFinalView, "PlayInAnimationAsync", 1,
    BeforeHifFinalView_PlayInAsync_Hook,&BeforeHifFinalView_PlayInAsync_Orig
};
AutoHookMethod _regReleaseShowAsync{
    &_clsHifReleaseView, "ShowAsync", 2, HifReleaseView_ShowAsync_Hook, &HifReleaseView_ShowAsync_Orig
};

// ==================== Implementation & Slices ====================

// -------------------- Hif Background Adjust & Audition --------------------

int ComputeGridColumnCount(const Rect& rect) {
    if (rect.width <= rect.height || rect.height <= 0.0f) return kPortraitGridColumns;
    const float rectAspect = rect.width / rect.height;
    return rectAspect > LandscapeAnim::kUltrawideAspectThreshold ? kUltrawideGridColumns : kLandscapeGridColumns;
}

// Campus.Common.HifBackgroundAdjustView.AdjustUi
void HifBgAdjust_AdjustUi_Hook(void* self, const MethodInfo* method) {
    const bool adaptLandscape = LandscapeAnim::ShouldAdaptLandscape();
    const Rect rect = unity::GetRect(_offParentRect.Ref(self));
    const int targetColumns = adaptLandscape ? ComputeGridColumnCount(rect) : kPortraitGridColumns;
    const int currentColumns = _offPosXCount.Read<int>(self);
    if (currentColumns > 0 && currentColumns != targetColumns) {
        _offPosXCount.Write<int>(self, targetColumns);
        log_write<kLog>(
            L"[loading] HifBackgroundAdjustView cols {} -> {} (rect={:.0f}x{:.0f})\n", currentColumns, targetColumns,
            rect.width, rect.height
        );
    }

    HifBgAdjust_AdjustUi_Orig(self, method);

    // Override onAdjustedUi callback's patternScale * logoScaleRatio scaling in landscape.
    if (!adaptLandscape) return;

    if (void* auditionView = unity::GetComponentInParent(self, &_clsHifAuditionView)) {
        LandscapeAnim::SetUniformScale(
            _offHifLogoRoot.Ref(auditionView), kAuditionContentScale, L"HifAudition/HifLogoRoot(post-AdjustUi)"
        );
    } else if (void* releaseView = unity::GetComponentInParent(self, &_clsHifReleaseView)) {
        LandscapeAnim::SetUniformScale(
            _offReleaseLogoRoot.Ref(releaseView), kAuditionContentScale, L"HifRelease/LogoRoot(post-AdjustUi)"
        );
    }
}

void ApplyHifAuditionLayout(void* view, void* rootTransform, bool adaptLandscape) {
    if (void* adjustView = _offAdjustView.Ref(view); unity::GetNativePtr(adjustView)) {
        HifBgAdjust_AdjustUi_Hook(adjustView, nullptr);
    }

    const float contentScale = adaptLandscape ? kAuditionContentScale : 1.0f;
    const float messageScale = adaptLandscape ? kMessageScale : 1.0f;

    // Preserve native patternScale * 0.831f logo scaling in portrait; landscape overrides it here.
    if (adaptLandscape) {
        LandscapeAnim::SetUniformScale(_offHifLogoRoot.Ref(view), contentScale, L"HifAudition/HifLogoRoot");
    }
    LandscapeAnim::SetUniformScale(
        unity::FindDescendant(rootTransform, {L"CanvasGroup", L"UIContentRoot"}), contentScale,
        L"HifAudition/UIContentRoot"
    );
    LandscapeAnim::SetUniformScale(
        unity::FindDescendant(rootTransform, {L"CanvasGroup", L"Background", L"LoadingMessageRoot"}), messageScale,
        L"HifAudition/LoadingMessageRoot"
    );
}

// -------------------- Hif Loading --------------------

void ApplyHifLoadingLayout(void* /*view*/, void* rootTransform, bool adaptLandscape) {
    const float cardScale = adaptLandscape ? kHifCardScale : 1.0f;
    const float messageScale = adaptLandscape ? kMessageScale : 1.0f;

    if (void* decoPattern = unity::FindDescendant(
            rootTransform, {L"CanvasGroup", L"Background", L"Deco", L"AdvLoadingDecoPattern"}
        )) {
        LandscapeAnim::ExtendAdvLoadingDecoPattern(
            decoPattern, adaptLandscape, LandscapeAnim::kLandscapeDecoScale
        );
        if (void* decoHif = unity::FindChild(LandscapeAnim::FindDecoRoot(decoPattern), L"Hif")) {
            LandscapeAnim::SetAnchoredPositionX(
                decoHif, adaptLandscape ? kHifDecoUltrawideOffsetX : 0.0f, L"HifLoading/DecoHif"
            );
        }
    }

    void* contentRoot = unity::FindDescendant(rootTransform, {L"CanvasGroup", L"UIContentRoot"});
    if (!contentRoot) return;

    LandscapeAnim::SetUniformScale(
        unity::FindChild(contentRoot, L"CommonWhiteBg"), cardScale, L"HifLoading/CommonWhiteBg"
    );
    LandscapeAnim::SetUniformScale(
        unity::FindChild(contentRoot, L"LogoAnimation"), cardScale, L"HifLoading/LogoAnimation"
    );
    LandscapeAnim::SetUniformScale(
        unity::FindChild(contentRoot, L"AuditionResultRoot"), cardScale, L"HifLoading/AuditionResultRoot"
    );
    LandscapeAnim::SetUniformScale(
        unity::FindChild(contentRoot, L"LoadingMessageRoot"), messageScale, L"HifLoading/LoadingMessageRoot"
    );
}

// -------------------- Hif Story & Release Overlays --------------------

void ApplyHifStoryLayout(void* rootTransform, StoryLayoutKind kind, bool adaptLandscape) {
    void* uiRoot = unity::FindChild(rootTransform, L"UIRoot");
    if (!uiRoot) return;

    LandscapeAnim::SetSizeDeltaX(
        unity::FindChild(uiRoot, L"Bg"), adaptLandscape ? kStoryBgExtraWidth : 0.0f, L"HifStory/Bg"
    );

    const float contentScale = adaptLandscape ? kStoryContentScale : 1.0f;
    if (kind == StoryLayoutKind::BeforeFinalRelease) {
        // BeforeHifFinalRoundReleaseOverlay animates EffectCommonSpread from zero, so leave its scale untouched.
        LandscapeAnim::SetUniformScale(unity::FindChild(uiRoot, L"Title"), contentScale, L"HifBeforeFinal/Title");
        LandscapeAnim::SetUniformScale(unity::FindChild(uiRoot, L"Icon"), contentScale, L"HifBeforeFinal/Icon");
        LandscapeAnim::SetUniformScale(
            unity::FindChild(uiRoot, L"TitleLine"), contentScale, L"HifBeforeFinal/TitleLine"
        );
        LandscapeAnim::SetUniformScale(
            unity::FindChild(uiRoot, L"Description"), contentScale, L"HifBeforeFinal/Description"
        );
        return;
    }

    const bool isEndView = (kind == StoryLayoutKind::End);
    const float effectScale = kStoryEffectBaseScale * contentScale;
    LandscapeAnim::SetUniformScale(unity::FindChild(uiRoot, L"Effect"), effectScale, L"HifStory/Effect", true);
    LandscapeAnim::SetUniformScale(
        unity::FindChild(uiRoot, isEndView ? L"ScaleRoot" : L"HifLogo"), contentScale,
        isEndView ? L"HifStory/ScaleRoot" : L"HifStory/HifLogo"
    );
    LandscapeAnim::SetUniformScale(unity::FindChild(uiRoot, L"Line"), contentScale, L"HifStory/Line");
    LandscapeAnim::SetUniformScale(unity::FindChild(uiRoot, L"Description"), contentScale, L"HifStory/Description");
}

// Campus.InGame.HifOpeningScheduleStoryView.PlayAsync
UniTaskStub* HifOpeningView_PlayAsync_Hook(
    UniTaskStub* ret, void* self, bool isFinalRound, void* cancelToken, const MethodInfo* method
) {
    HifOpeningView_PlayAsync_Orig(ret, self, isFinalRound, cancelToken, method);

    if (void* rootTransform = unity::GetComponentTransform(self)) {
        ApplyHifStoryLayout(rootTransform, StoryLayoutKind::Opening, LandscapeAnim::ShouldAdaptLandscape());
    }
    return ret;
}

// Campus.InGame.HifEndScheduleStoryView.PlayAsync
UniTaskStub* HifEndView_PlayAsync_Hook(
    UniTaskStub* ret, void* self, bool isFinal, int count, void* cancelToken, const MethodInfo* method
) {
    HifEndView_PlayAsync_Orig(ret, self, isFinal, count, cancelToken, method);

    if (void* rootTransform = unity::GetComponentTransform(self)) {
        ApplyHifStoryLayout(rootTransform, StoryLayoutKind::End, LandscapeAnim::ShouldAdaptLandscape());
    }
    return ret;
}

// Campus.Common.BeforeHifFinalRoundReleaseOverlayView.PlayInAnimationAsync
UniTaskStub*
BeforeHifFinalView_PlayInAsync_Hook(UniTaskStub* ret, void* self, void* cancelToken, const MethodInfo* method) {
    BeforeHifFinalView_PlayInAsync_Orig(ret, self, cancelToken, method);

    if (void* rootTransform = unity::GetComponentTransform(self)) {
        ApplyHifStoryLayout(rootTransform, StoryLayoutKind::BeforeFinalRelease, LandscapeAnim::ShouldAdaptLandscape());
    }
    return ret;
}

// Campus.OutGame.ProduceHifReleaseOverlayView.ShowAsync
UniTaskStub* HifReleaseView_ShowAsync_Hook(
    UniTaskStub* ret, void* self, void* screenAction, void* cancelToken, const MethodInfo* method
) {
    HifReleaseView_ShowAsync_Orig(ret, self, screenAction, cancelToken, method);

    if (void* adjustView = _offReleaseAdjustView.Ref(self); unity::GetNativePtr(adjustView)) {
        HifBgAdjust_AdjustUi_Hook(adjustView, nullptr);
    }
    if (LandscapeAnim::ShouldAdaptLandscape()) {
        LandscapeAnim::SetUniformScale(_offReleaseLogoRoot.Ref(self), kAuditionContentScale, L"HifRelease/LogoRoot");
    }
    return ret;
}

} // namespace
