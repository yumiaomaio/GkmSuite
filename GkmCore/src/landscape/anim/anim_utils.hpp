#pragma once

#include "core/config/main.hpp"
#include "core/util/log.hpp"
#include "il2cpp/unity/object.hpp"
#include "il2cpp/unity/rect_transform.hpp"
#include "il2cpp/unity/transform.hpp"
#include "il2cpp/unity/types.hpp"
#include "state/state_core.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string_view>

namespace LandscapeAnim {

constexpr float kLogicalCanvasHeight = 1080.0f;
constexpr float kPortraitLogicalWidth = 1080.0f;
constexpr float kPortraitLogicalHeight = 1920.0f;
constexpr float kPortraitContentAspect = 0.75f;
constexpr float kPortraitToLandscapeScale = kLogicalCanvasHeight / kPortraitLogicalHeight;
constexpr float kUltrawideAspectThreshold = 2.2f;
constexpr float kHifGradientUltrawideScale = 1.15f;
constexpr float kBackdropEdgePadding = 120.0f;
constexpr float kScaleEpsilon = 0.001f;
constexpr float kPixelEpsilon = 0.1f;

struct UniTaskStub {
    void* source;
    uint64_t tokenAndPad;
};

struct ExtraDecoTileSpec {
    std::wstring_view sourceName;
    std::wstring_view cloneName;
    const char* cloneNameUtf8;
    unity::Vector2 anchoredPos;
};

inline bool ShouldAdaptLandscape() {
    return Config::enabled && State::GetPhysAspect() > 1.0f;
}

inline float ComputeCanvasAspect(void* rootTransform) {
    const unity::Rect rect = unity::GetRect(rootTransform);
    if (rect.height > 0.0f) return rect.width / rect.height;
    return std::max(State::GetPhysAspect(), 1.0f);
}

inline float ComputeCanvasLogicalWidth(void* rootTransform) {
    return kLogicalCanvasHeight * ComputeCanvasAspect(rootTransform);
}

inline bool SetScaleIfChanged(void* transform, const unity::Vector3& target, const wchar_t* tag = nullptr) {
    void* native = unity::GetNativePtr(transform);
    if (!native) return false;

    const unity::Vector3 current = unity::GetLocalScale(native);
    if (std::abs(current.x - target.x) < kScaleEpsilon && std::abs(current.y - target.y) < kScaleEpsilon &&
        std::abs(current.z - target.z) < kScaleEpsilon) {
        return false;
    }

    unity::Vector3 next = target;
    unity::SetLocalScale(native, &next);
    if (tag) {
        log_write<kVerboseLog>(
            L"[anim] {} scale ({:.3f},{:.3f},{:.3f}) -> ({:.3f},{:.3f},{:.3f})\n", tag, current.x, current.y, current.z,
            target.x, target.y, target.z
        );
    }
    return true;
}

inline bool SetUniformScale(void* transform, float scale, const wchar_t* tag, bool scaleZ = false) {
    void* native = unity::GetNativePtr(transform);
    if (!native) return false;
    const unity::Vector3 current = unity::GetLocalScale(native);
    return SetScaleIfChanged(transform, unity::Vector3{scale, scale, scaleZ ? scale : current.z}, tag);
}

inline bool SetScaleX(void* transform, float scaleX, const wchar_t* tag) {
    void* native = unity::GetNativePtr(transform);
    if (!native) return false;
    const unity::Vector3 current = unity::GetLocalScale(native);
    return SetScaleIfChanged(transform, unity::Vector3{scaleX, current.y, current.z}, tag);
}

inline bool SetSizeDeltaX(void* rectTransform, float width, const wchar_t* tag) {
    if (!unity::GetNativePtr(rectTransform)) return false;
    const unity::Vector2 current = unity::GetSizeDelta(rectTransform);
    if (std::abs(current.x - width) < kPixelEpsilon) return false;

    unity::SetSizeDelta(rectTransform, unity::Vector2{width, current.y});
    if (tag) {
        log_write<kVerboseLog>(L"[anim] {} sizeDelta.x {:.1f} -> {:.1f}\n", tag, current.x, width);
    }
    return true;
}

inline bool SetAnchoredPositionX(void* rectTransform, float posX, const wchar_t* tag) {
    if (!unity::GetNativePtr(rectTransform)) return false;
    const unity::Vector2 current = unity::GetAnchoredPosition(rectTransform);
    if (std::abs(current.x - posX) < kPixelEpsilon) return false;

    unity::SetAnchoredPosition(rectTransform, unity::Vector2{posX, current.y});
    if (tag) {
        log_write<kVerboseLog>(L"[anim] {} anchoredPos.x {:.1f} -> {:.1f}\n", tag, current.x, posX);
    }
    return true;
}

inline void EnsureClonedDecoTile(void* containerTransform, const ExtraDecoTileSpec& spec, bool active) {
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

inline void ExtendAdvLoadingDecoPattern(void* decoPatternRoot, bool adaptLandscape) {
    constexpr float kNormalStepX = 1504.4f;
    constexpr float kNormalBaseX = 36.0f;
    constexpr float kNormalTopY = -362.0f;
    constexpr float kNormalBotY = -3370.0f;
    constexpr float kHifStepX = 2048.0f;
    constexpr float kHifY = 1024.0f;

    void* decoRoot = unity::FindChild(decoPatternRoot, L"DecoRoot");
    if (!decoRoot) return;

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
inline void
ApplyHifGradientUltrawide(void* loadingBgColorView, float canvasAspect, bool adaptLandscape, const wchar_t* tag) {
    const float gradientScale =
        (adaptLandscape && canvasAspect > kUltrawideAspectThreshold) ? kHifGradientUltrawideScale : 1.0f;
    SetUniformScale(unity::FindDescendant(loadingBgColorView, {L"HifGradientColor", L"Root"}), gradientScale, tag);
}

inline void ExpandOutRootBars(void* outRoot, float canvasWidth, bool adaptLandscape, const wchar_t* tag) {
    constexpr float kOutRootBaseWidth = 1500.0f;
    if (!outRoot) return;

    const float barWidth =
        adaptLandscape ? std::max(kOutRootBaseWidth, canvasWidth + kBackdropEdgePadding) : kOutRootBaseWidth;
    for (const wchar_t* branchName : {L"Upper", L"Under"}) {
        void* branchRoot = unity::FindDescendant(outRoot, {branchName, L"Root"});
        SetSizeDeltaX(unity::FindChild(branchRoot, L"White1"), barWidth, tag);
        SetSizeDeltaX(unity::FindChild(branchRoot, L"Gradient"), barWidth, tag);
        SetSizeDeltaX(unity::FindChild(branchRoot, L"White2"), barWidth, tag);
    }
}

inline float ScaleContentAreaToFitHeight(
    void* measureTarget, void* scaleTarget, bool adaptLandscape, float fallbackHeight, const wchar_t* tag
) {
    if (!measureTarget || !scaleTarget) return 1.0f;

    const unity::Rect rect = unity::GetRect(measureTarget);
    const float containerHeight = (rect.height > 0.0f) ? rect.height : fallbackHeight;
    const float scale = adaptLandscape ? std::min(1.0f, kLogicalCanvasHeight / containerHeight) : 1.0f;
    SetUniformScale(scaleTarget, scale, tag);
    return scale;
}

template <void (*ApplyFn)(void* view, void* rootTransform, bool adaptLandscape)> struct LoadingOnShowHook {
    static inline UniTaskStub* (*Orig)(
        UniTaskStub* ret, void* self, void* param, void* cancelToken, const MethodInfo* method
    ) = nullptr;

    static UniTaskStub* Detour(UniTaskStub* ret, void* self, void* param, void* cancelToken, const MethodInfo* method) {
        Orig(ret, self, param, cancelToken, method);
        if (void* rootTransform = unity::GetComponentTransform(self)) {
            ApplyFn(self, rootTransform, ShouldAdaptLandscape());
        }
        return ret;
    }
};

} // namespace LandscapeAnim
