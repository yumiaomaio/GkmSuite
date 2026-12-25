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

namespace LandscapeAnim {

constexpr float kLogicalCanvasWidth = 1920.0f;
constexpr float kLogicalCanvasHeight = 1080.0f;
constexpr float kPortraitLogicalWidth = 1080.0f;
constexpr float kPortraitLogicalHeight = 1920.0f;
constexpr float kPortraitContentAspect = 0.75f;
constexpr float kPortraitToLandscapeScale = kLogicalCanvasHeight / kPortraitLogicalHeight;
// Geometric midpoint between 1.0 and 0.5625: avoids oversized portrait tiles without over-dense tiling on desktop.
constexpr float kLandscapeDecoScale = 0.75f;
constexpr float kUltrawideAspectThreshold = 2.2f;
constexpr float kHifGradientUltrawideScale = 1.15f;
constexpr float kBackdropEdgePadding = 120.0f;
constexpr float kScaleEpsilon = 0.001f;
constexpr float kPixelEpsilon = 0.1f;

struct UniTaskStub {
    void* source;
    uint64_t tokenAndPad;
};

inline bool ShouldAdaptLandscape() {
    return Config::enabled && State::GetPhysAspect() > 1.0f;
}

inline unity::Vector2 ComputeCanvasLogicalSize(void* rootTransform) {
    const unity::Rect rect = unity::GetRect(rootTransform);
    if (rect.width > 0.0f && rect.height > 0.0f) {
        return {rect.width, rect.height};
    }
    const float aspect = std::max(State::GetPhysAspect(), 1.0f);
    // LoadingCanvas uses CanvasScaler Expand mode (1920x1080 reference).
    constexpr float kRefAspect = kLogicalCanvasWidth / kLogicalCanvasHeight;
    if (aspect >= kRefAspect) {
        return {kLogicalCanvasHeight * aspect, kLogicalCanvasHeight};
    }
    return {kLogicalCanvasWidth, kLogicalCanvasWidth / aspect};
}

inline float ComputeCanvasAspect(void* rootTransform) {
    const unity::Vector2 size = ComputeCanvasLogicalSize(rootTransform);
    return (size.y > 0.0f) ? (size.x / size.y) : std::max(State::GetPhysAspect(), 1.0f);
}

inline float ComputeCanvasLogicalWidth(void* rootTransform) {
    return ComputeCanvasLogicalSize(rootTransform).x;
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

inline float ScaleContentAreaToFitHeight(
    void* measureTarget, void* scaleTarget, bool adaptLandscape, float fallbackHeight, const wchar_t* tag,
    float canvasHeight = kLogicalCanvasHeight
) {
    if (!measureTarget || !scaleTarget) return 1.0f;

    const unity::Rect rect = unity::GetRect(measureTarget);
    const float containerHeight = (rect.height > 0.0f) ? rect.height : fallbackHeight;
    const float scale = adaptLandscape ? std::min(1.0f, canvasHeight / containerHeight) : 1.0f;
    SetUniformScale(scaleTarget, scale, tag);
    return scale;
}

// Shared multi-TU background/transition helpers (implemented in anim_utils.cpp).
void* FindDecoRoot(void* decoPatternRoot);
void ExtendAdvLoadingDecoPattern(void* decoPatternRoot, bool adaptLandscape, float landscapeDecoScale = 1.0f);
void ApplyHifGradientUltrawide(void* loadingBgColorView, float canvasAspect, bool adaptLandscape, const wchar_t* tag);
void ExpandOutRootBars(void* outRoot, unity::Vector2 canvasSize, bool adaptLandscape, const wchar_t* tag);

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
