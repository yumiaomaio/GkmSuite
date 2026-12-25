/**
 * @file anim_utils.cpp
 * @brief Shared background pattern tiling, scaling wrappers, and transition bar helpers for landscape animations.
 *
 * Key Mechanisms:
 * - Deco Scale Wrapper: Inserts a stretch `GkmDecoScaleRoot` between `AdvLoadingDecoPattern` and `DecoRoot` at
 *   `DecoRoot`'s original sibling index so Timeline scroll tracks stay untouched while scaling pattern density.
 * - Tile Extension: Clones extra `Normal` and `Hif` tile columns on demand and toggles them with orientation.
 */

#include "landscape/anim/anim_utils.hpp"

#include <algorithm>
#include <string_view>

namespace LandscapeAnim {

namespace {

struct ExtraDecoTileSpec {
    std::wstring_view sourceName;
    std::wstring_view cloneName;
    const char* cloneNameUtf8;
    unity::Vector2 anchoredPos;
};

void EnsureClonedDecoTile(void* containerTransform, const ExtraDecoTileSpec& spec, bool active) {
    void* tileTransform = unity::FindChild(containerTransform, spec.cloneName);
    if (!tileTransform) {
        void* sourceTransform = unity::FindChild(containerTransform, spec.sourceName);
        void* sourceGo = unity::GetGameObject(sourceTransform);
        void* clonedGo = unity::Instantiate(sourceGo);
        if (!clonedGo) return;

        unity::SetName(clonedGo, spec.cloneNameUtf8);
        tileTransform = unity::GetGameObjectTransform(clonedGo);
        if (!tileTransform) return;

        unity::SetParent(tileTransform, containerTransform, false);
        unity::SetAnchoredPosition(tileTransform, spec.anchoredPos);
    }

    unity::SetGameObjectActive(unity::GetGameObject(tileTransform), active);
}

void EnsureDecoScaleWrapper(void* decoPatternRoot, void* decoRoot, float landscapeScale, bool adaptLandscape) {
    if (!decoPatternRoot || !decoRoot) return;

    void* scaleRoot = unity::FindChild(decoPatternRoot, L"GkmDecoScaleRoot");
    if (!scaleRoot) {
        if (!adaptLandscape || landscapeScale >= 0.999f) return;

        const int siblingIdx = unity::GetSiblingIndex(decoRoot);
        void* go = unity::CreateGameObject("GkmDecoScaleRoot");
        if (!go) return;
        scaleRoot = unity::AddComponent(go, &unity::classes::RectTransform);
        if (!scaleRoot) return;

        unity::SetParent(scaleRoot, decoPatternRoot, false);
        unity::SetSiblingIndex(scaleRoot, siblingIdx);
        unity::SetAnchorMin(scaleRoot, unity::Vector2{0.0f, 0.0f});
        unity::SetAnchorMax(scaleRoot, unity::Vector2{1.0f, 1.0f});
        unity::SetSizeDelta(scaleRoot, unity::Vector2{0.0f, 0.0f});
        unity::SetAnchoredPosition(scaleRoot, unity::Vector2{0.0f, 0.0f});
        unity::SetParent(decoRoot, scaleRoot, false);
    }

    SetUniformScale(scaleRoot, adaptLandscape ? landscapeScale : 1.0f, L"AdvLoadingDecoPattern/GkmDecoScaleRoot");
}

} // namespace

void* FindDecoRoot(void* decoPatternRoot) {
    if (!decoPatternRoot) return nullptr;
    if (void* scaleRoot = unity::FindChild(decoPatternRoot, L"GkmDecoScaleRoot")) {
        if (void* wrapped = unity::FindChild(scaleRoot, L"DecoRoot")) return wrapped;
    }
    return unity::FindChild(decoPatternRoot, L"DecoRoot");
}

void ExtendAdvLoadingDecoPattern(void* decoPatternRoot, bool adaptLandscape, float landscapeDecoScale) {
    constexpr float kNormalStepX = 1504.4f;
    constexpr float kNormalBaseX = 36.0f;
    constexpr float kNormalTopY = -362.0f;
    constexpr float kNormalBotY = -3370.0f;
    constexpr float kHifStepX = 2048.0f;
    constexpr float kHifY = 1024.0f;

    void* decoRoot = FindDecoRoot(decoPatternRoot);
    if (!decoRoot) return;
    EnsureDecoScaleWrapper(decoPatternRoot, decoRoot, landscapeDecoScale, adaptLandscape);

    // Some prefabs (e.g., LiveTransitionLoading) already include a left-side Normal tile column.
    if (void* normalRoot = unity::FindChild(decoRoot, L"Normal")) {
        if (!unity::FindChild(normalRoot, L"AdvLoadingDeco (5)")) {
            constexpr ExtraDecoTileSpec kNormalLeftExtras[] = {
                {L"AdvLoadingDeco (4)",
                 L"GkmExtraNormalTopL",
                 "GkmExtraNormalTopL",
                 {kNormalBaseX - kNormalStepX, kNormalTopY}},
                {L"AdvLoadingDeco (3)",
                 L"GkmExtraNormalBotL",
                 "GkmExtraNormalBotL",
                 {kNormalBaseX - kNormalStepX, kNormalBotY}},
                {L"AdvLoadingDeco (4)",
                 L"GkmExtraNormalTopL2",
                 "GkmExtraNormalTopL2",
                 {kNormalBaseX - 2.0f * kNormalStepX, kNormalTopY}},
                {L"AdvLoadingDeco (3)",
                 L"GkmExtraNormalBotL2",
                 "GkmExtraNormalBotL2",
                 {kNormalBaseX - 2.0f * kNormalStepX, kNormalBotY}},
            };
            for (const auto& spec : kNormalLeftExtras) {
                EnsureClonedDecoTile(normalRoot, spec, adaptLandscape);
            }
        }
        constexpr ExtraDecoTileSpec kNormalRightExtras[] = {
            {L"AdvLoadingDeco (1)",
             L"GkmExtraNormalTopR",
             "GkmExtraNormalTopR",
             {kNormalBaseX + 2.0f * kNormalStepX, kNormalTopY}},
            {L"AdvLoadingDeco (2)",
             L"GkmExtraNormalBotR",
             "GkmExtraNormalBotR",
             {kNormalBaseX + 2.0f * kNormalStepX, kNormalBotY}},
        };
        for (const auto& spec : kNormalRightExtras) {
            EnsureClonedDecoTile(normalRoot, spec, adaptLandscape);
        }
    }

    if (void* hifRoot = unity::FindChild(decoRoot, L"Hif")) {
        constexpr ExtraDecoTileSpec kHifExtras[] = {
            {L"AdvHifLoadingDeco", L"GkmExtraHifBotL", "GkmExtraHifBotL", {-kHifStepX, -kHifY}},
            {L"AdvHifLoadingDeco (2)", L"GkmExtraHifTopL", "GkmExtraHifTopL", {-kHifStepX, kHifY}},
            {L"AdvHifLoadingDeco", L"GkmExtraHifBotR", "GkmExtraHifBotR", {2.0f * kHifStepX, -kHifY}},
            {L"AdvHifLoadingDeco (2)", L"GkmExtraHifTopR", "GkmExtraHifTopR", {2.0f * kHifStepX, kHifY}},
        };
        for (const auto& spec : kHifExtras) {
            EnsureClonedDecoTile(hifRoot, spec, adaptLandscape);
        }
    }
}

// Expand -45 deg rotated HifGradientColor stripes when ultrawide diagonals exceed 2500 px width.
void ApplyHifGradientUltrawide(void* loadingBgColorView, float canvasAspect, bool adaptLandscape, const wchar_t* tag) {
    const float gradientScale =
        (adaptLandscape && canvasAspect > kUltrawideAspectThreshold) ? kHifGradientUltrawideScale : 1.0f;
    SetUniformScale(unity::FindDescendant(loadingBgColorView, {L"HifGradientColor", L"Root"}), gradientScale, tag);
}

void ExpandOutRootBars(void* outRoot, unity::Vector2 canvasSize, bool adaptLandscape, const wchar_t* tag) {
    constexpr float kOutRootBaseWidth = 1500.0f;
    constexpr float kInvSqrt2 = 0.70710678f;
    if (!outRoot) return;

    // Upper/Under branches are rotated +-45 deg, so full-corner coverage needs (W + H) / sqrt(2).
    const float diagonalSpan = (canvasSize.x + canvasSize.y) * kInvSqrt2;
    const float barWidth =
        adaptLandscape ? std::max(kOutRootBaseWidth, diagonalSpan + kBackdropEdgePadding) : kOutRootBaseWidth;
    for (const wchar_t* branchName : {L"Upper", L"Under"}) {
        void* branchRoot = unity::FindDescendant(outRoot, {branchName, L"Root"});
        SetSizeDeltaX(unity::FindChild(branchRoot, L"White1"), barWidth, tag);
        SetSizeDeltaX(unity::FindChild(branchRoot, L"Gradient"), barWidth, tag);
        SetSizeDeltaX(unity::FindChild(branchRoot, L"White2"), barWidth, tag);
    }
}

} // namespace LandscapeAnim
