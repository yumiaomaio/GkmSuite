/**
 * @file vlsrp.cpp
 * @brief Universal Render Pipeline render target and resolution management for widescreen adaptation.
 *
 * Key Mechanisms:
 * - Direct Resolution Interception: Hooks VLUtility.GetLimitedResolution (5- and 6-parameter overloads),
 *   avoiding legacy sentinel parameter spoofing and preventing infinite RenderTexture reconstruction loops.
 * - Dynamic RT Sizing: Computes RT dimensions per scene state (LiveExpandMode, AdvExpand, OutGame) multiplied
 *   by supersample ratios, strictly even-aligned for GPU/encoder compatibility.
 * - RenderScale Normalization: Clamps UniversalAdditionalCameraData.m_RenderScale to 1.0f to avoid compounding.
 */

#include "render/vlsrp.hpp"
#include "render/coordinator.hpp"

#include "core/hook_registry.hpp"
#include "core/util/log.hpp"
#include "core/util/platform.hpp"
#include "il2cpp/types.hpp"
#include "il2cpp/unity/object.hpp"
#include "state/lifecycle_state.hpp"
#include "state/state_core.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <optional>
#include <string_view>

namespace Render::VLSRP {
namespace {

using unity::Vector2;

// ==================== Constants & Types ====================
constexpr bool kLog = true;
constexpr int kHardwareMaxTextureEdge = 16384;
constexpr int kMinRenderTargetEdge = 128;
constexpr float kAspect16_9 = 16.0f / 9.0f;
constexpr float kAspect21_9 = 2.35f;

struct ValueTupleIntInt {
    int32_t Item1; // width
    int32_t Item2; // height
};

struct TargetResolution {
    int width = kMinRenderTargetEdge;
    int height = kMinRenderTargetEdge;
};

struct ResolutionLogState {
    int width = 0;
    int height = 0;
    bool expand = false;
    int absoluteShortEdge = -1;
    std::wstring_view src;
};

// ==================== IL2CPP Metadata Reflection ====================
using UpdateRTFn_t = void (*)(void* self, const MethodInfo* method);
using InstanceIntFn_t = int32_t (*)(void* self, const MethodInfo* method);

il2cpp::AutoClass _clsVLSRP{"VLSRPCameraController", "VL.Rendering", "vl-unity.Runtime"};
il2cpp::AutoClass _clsAddCameraData{
    "UniversalAdditionalCameraData", "UnityEngine.Rendering.Universal", "Unity.RenderPipelines.Universal.Runtime"
};
il2cpp::AutoClass _clsTexture{"Texture", "UnityEngine", "UnityEngine.CoreModule"};
il2cpp::AutoClass _clsLiveCamHelper{"LiveSceneCameraHelper", "Campus.Live", "Assembly-CSharp"};
il2cpp::AutoClass _clsVLUtility{"VLUtility", "VL", "vl-unity.Runtime"};

il2cpp::AutoField _offAdditionalCameraData{&_clsVLSRP, "_additionalCameraData"};
il2cpp::AutoField _offRenderScale{&_clsAddCameraData, "m_RenderScale"};
il2cpp::AutoField _offVLSRPTarget{&_clsVLSRP, "_targetTexture"};

il2cpp::AutoMethod<InstanceIntFn_t> _fnTexWidth{&_clsTexture, "get_width", 0};
il2cpp::AutoMethod<InstanceIntFn_t> _fnTexHeight{&_clsTexture, "get_height", 0};
il2cpp::AutoMethod<UpdateRTFn_t> _fnVLSRP_UpdateRT{&_clsVLSRP, "UpdateRenderTarget", 0};

// ==================== Internal State ====================
void* activeVLSRP = nullptr;
float liveNativeAspect = kAspect21_9;
// Bounds mirror record::kLiveTargetShortEdgeMin/Max.
std::atomic temporaryTargetShortEdge{0};
ResolutionLogState lastLoggedResolution{};

// ==================== Hook Declarations & Orig ====================
void LiveCamera_SetVLAspectRatio_Hook(void* self, bool isFailedLiveAspectRatio, const MethodInfo* method);
decltype(&LiveCamera_SetVLAspectRatio_Hook) LiveCamera_SetVLAspectRatio_Orig = nullptr;

void VLSRPCamera_UpdateRT_Hook(void* self, const MethodInfo* method);
decltype(&VLSRPCamera_UpdateRT_Hook) VLSRPCamera_UpdateRT_Orig = nullptr;

ValueTupleIntInt VLUtility_GetLimitedResolution5_Hook(
    int32_t screenWidth, int32_t screenHeight, Vector2 aspectRatio, int32_t maxBufferPixel, float bufferScale,
    const MethodInfo* method
);
decltype(&VLUtility_GetLimitedResolution5_Hook) VLUtility_GetLimitedResolution5_Orig = nullptr;

ValueTupleIntInt VLUtility_GetLimitedResolution6_Hook(
    int32_t screenWidth, int32_t screenHeight, Vector2 aspectRatio, int32_t maxBufferPixel, float bufferScale,
    bool firstCall, const MethodInfo* method
);
decltype(&VLUtility_GetLimitedResolution6_Hook) VLUtility_GetLimitedResolution6_Orig = nullptr;

// ==================== Auto Registration ====================
AutoHookMethod _regLiveAspect{
    &_clsLiveCamHelper, "SetVLCameraAspectRatio", 1, LiveCamera_SetVLAspectRatio_Hook, &LiveCamera_SetVLAspectRatio_Orig
};
AutoHookMethod _regUpdateRT{&_clsVLSRP, "UpdateRenderTarget", 0, VLSRPCamera_UpdateRT_Hook, &VLSRPCamera_UpdateRT_Orig};
AutoHookMethod _regGetLimitedRes5{
    &_clsVLUtility, "GetLimitedResolution", 5, VLUtility_GetLimitedResolution5_Hook,
    &VLUtility_GetLimitedResolution5_Orig
};
AutoHookMethod _regGetLimitedRes6{
    &_clsVLUtility, "GetLimitedResolution", 6, VLUtility_GetLimitedResolution6_Hook,
    &VLUtility_GetLimitedResolution6_Orig
};

// ==================== Implementation & Slices ====================

// -------------------- Live Aspect & RenderTarget Guard --------------------

// Campus.Live.LiveSceneCameraHelper.SetVLCameraAspectRatio
void LiveCamera_SetVLAspectRatio_Hook(void* self, bool isFailedLiveAspectRatio, const MethodInfo* method) {
    liveNativeAspect = isFailedLiveAspectRatio ? kAspect16_9 : kAspect21_9;
    log_write<kLog>(
        L"[vlsrp] SetVLCameraAspectRatio: isFailed={} -> nativeAspect={:.4f}\n", isFailedLiveAspectRatio,
        liveNativeAspect
    );
    LiveCamera_SetVLAspectRatio_Orig(self, isFailedLiveAspectRatio, method);
}

// VL.Rendering.VLSRPCameraController.UpdateRenderTarget
void VLSRPCamera_UpdateRT_Hook(void* self, const MethodInfo* method) {
    activeVLSRP = self;
    if (void* addCamData = _offAdditionalCameraData.Ref<void>(self)) {
        if (auto* renderScale = _offRenderScale.Ptr<float>(addCamData); renderScale && *renderScale != 1.0f) {
            *renderScale = 1.0f;
        }
    }
    VLSRPCamera_UpdateRT_Orig(self, method);
    LiveRenderTargetChanged.publish();
}

// -------------------- Resolution Calculation --------------------

TargetResolution ClampTargetResolution(int width, int height) {
    constexpr int kCap = kHardwareMaxTextureEdge & ~1;
    int w = std::max<int>(1, width);
    int h = std::max<int>(1, height);
    const int maxDim = std::max<int>(w, h);
    if (maxDim > kCap) {
        const double shrink = static_cast<double>(kCap) / static_cast<double>(maxDim);
        w = static_cast<int>(std::lround(static_cast<double>(w) * shrink));
        h = static_cast<int>(std::lround(static_cast<double>(h) * shrink));
    }

    auto alignEvenClamped = [kCap](int dim) {
        dim = std::clamp(dim, kMinRenderTargetEdge, kCap);
        if (dim & 1) {
            dim = (dim + 1 <= kCap) ? (dim + 1) : (dim - 1);
        }
        return std::max<int>(kMinRenderTargetEdge, dim);
    };

    return {alignEvenClamped(w), alignEvenClamped(h)};
}

TargetResolution ComputeRawTargetSize(
    float clientWidth, float clientHeight, float scale, int absoluteShortEdge, const ResolutionPolicy& policy
) {
    if (absoluteShortEdge > 0) {
        const int shortEdge = std::clamp(absoluteShortEdge, kMinRenderTargetEdge, kHardwareMaxTextureEdge);
        const float aspect = (policy.targetAspect > 0.01f) ? policy.targetAspect : kAspect16_9;
        const float width = (aspect >= 1.0f) ? (static_cast<float>(shortEdge) * aspect) : static_cast<float>(shortEdge);
        const float height =
            (aspect >= 1.0f) ? static_cast<float>(shortEdge) : (static_cast<float>(shortEdge) / aspect);
        return {static_cast<int>(std::round(width)), static_cast<int>(std::round(height))};
    }

    if (policy.shouldExpand) {
        return {
            static_cast<int>(std::round(clientWidth * scale)),
            static_cast<int>(std::round(clientHeight * scale)),
        };
    }

    // Native aspect letterboxed inside the window
    float baseHeight = clientHeight * scale;
    float baseWidth = baseHeight * policy.targetAspect;
    if (baseWidth > clientWidth * scale) {
        baseWidth = clientWidth * scale;
        baseHeight = baseWidth / policy.targetAspect;
    }
    return {static_cast<int>(std::round(baseWidth)), static_cast<int>(std::round(baseHeight))};
}

void LogResolutionIfChanged(
    const TargetResolution& res, const ResolutionPolicy& policy, float scale, int absoluteShortEdge
) {
    if (res.width == lastLoggedResolution.width && res.height == lastLoggedResolution.height &&
        policy.shouldExpand == lastLoggedResolution.expand && policy.srcName == lastLoggedResolution.src &&
        absoluteShortEdge == lastLoggedResolution.absoluteShortEdge) {
        return;
    }

    lastLoggedResolution = {
        .width = res.width,
        .height = res.height,
        .expand = policy.shouldExpand,
        .absoluteShortEdge = absoluteShortEdge,
        .src = policy.srcName,
    };
    log_write<kLog && kVerboseLog>(
        L"[vlsrp] GetLimitedResolution: ss={:.2f} (scale={:.2f}x) abs={} src={} expand={} nativeAspect={:.4f} -> "
        L"{}x{}\n",
        policy.supersampleRatio, scale, absoluteShortEdge, policy.srcName, static_cast<int>(policy.shouldExpand),
        liveNativeAspect, res.width, res.height
    );
}

ValueTupleIntInt
ComputeTargetResolution(int32_t screenWidth, int32_t screenHeight, const std::optional<RectSize>& clientSize) {
    const float clientWidth = clientSize ? static_cast<float>(clientSize->width) : static_cast<float>(screenWidth);
    const float clientHeight = clientSize ? static_cast<float>(clientSize->height) : static_cast<float>(screenHeight);
    const float physAspect = (clientHeight > 0.0f) ? (clientWidth / clientHeight) : State::GetPhysAspect();

    const ResolutionPolicy policy = ResolveResolutionPolicy(physAspect);
    const float scale = std::sqrt(policy.supersampleRatio);
    const int absoluteShortEdge = policy.isLive ? temporaryTargetShortEdge.load(std::memory_order_relaxed) : 0;
    const TargetResolution raw = ComputeRawTargetSize(clientWidth, clientHeight, scale, absoluteShortEdge, policy);
    const TargetResolution clamped = ClampTargetResolution(raw.width, raw.height);

    LogResolutionIfChanged(clamped, policy, scale, absoluteShortEdge);
    return {clamped.width, clamped.height};
}

bool ShouldInterceptLimitedResolution(const std::optional<RectSize>& clientSize) {
    if (clientSize) return true;
    // Keep the temporary absolute edge valid while minimized instead of falling back for a frame.
    return LifecycleState::IsLiveActive() && temporaryTargetShortEdge.load(std::memory_order_relaxed) > 0;
}

// -------------------- GetLimitedResolution Hooks --------------------

// VL.VLUtility.GetLimitedResolution
ValueTupleIntInt VLUtility_GetLimitedResolution5_Hook(
    int32_t screenWidth, int32_t screenHeight, Vector2 aspectRatio, int32_t maxBufferPixel, float bufferScale,
    const MethodInfo* method
) {
    const auto clientSize = GetClientSize();
    if (!ShouldInterceptLimitedResolution(clientSize)) {
        return VLUtility_GetLimitedResolution5_Orig(
            screenWidth, screenHeight, aspectRatio, maxBufferPixel, bufferScale, method
        );
    }
    return ComputeTargetResolution(screenWidth, screenHeight, clientSize);
}

// VL.VLUtility.GetLimitedResolution
ValueTupleIntInt VLUtility_GetLimitedResolution6_Hook(
    int32_t screenWidth, int32_t screenHeight, Vector2 aspectRatio, int32_t maxBufferPixel, float bufferScale,
    bool firstCall, const MethodInfo* method
) {
    const auto clientSize = GetClientSize();
    if (!ShouldInterceptLimitedResolution(clientSize)) {
        return VLUtility_GetLimitedResolution6_Orig(
            screenWidth, screenHeight, aspectRatio, maxBufferPixel, bufferScale, firstCall, method
        );
    }
    return ComputeTargetResolution(screenWidth, screenHeight, clientSize);
}

} // namespace

// ==================== Public API ====================

// -------------------- RenderTarget Control & Query --------------------

bool UpdateRenderTarget() {
    void* instance = unity::FindFirstObject(&_clsVLSRP);
    if (!instance) {
        activeVLSRP = nullptr;
        log_write<kLog>(L"[vlsrp] UpdateRenderTarget: VLSRPCameraController not found in scene\n");
        return false;
    }
    activeVLSRP = instance;
    _fnVLSRP_UpdateRT(instance, nullptr);
    return true;
}

void* ActiveCameraController() {
    return activeVLSRP;
}

bool GetRenderTargetSize(int& width, int& height) {
    width = 0;
    height = 0;
    void* controller = activeVLSRP;
    if (!unity::GetNativePtr(controller)) {
        activeVLSRP = nullptr;
        return false;
    }
    void* target = _offVLSRPTarget.Ref<void>(controller);
    if (!unity::GetNativePtr(target)) return false;

    const int32_t texWidth = _fnTexWidth(target, nullptr);
    const int32_t texHeight = _fnTexHeight(target, nullptr);
    if (texWidth <= 0 || texHeight <= 0) return false;
    width = texWidth;
    height = texHeight;
    return true;
}

bool EstimateLandscapeSize(float supersampleRatio, int& width, int& height) {
    RECT monRc{};
    int rawW = 0;
    int rawH = 0;
    if (GetWindowMonitorRect(GetHWnd(), monRc)) {
        const RectSize sz = GetRectSize(monRc);
        rawW = sz.width;
        rawH = sz.height;
    } else if (const auto client = GetClientSize()) {
        rawW = client->width;
        rawH = client->height;
    }
    if (rawW <= 0 || rawH <= 0) return false;

    const float scale = std::sqrt(std::max<float>(1.0f, supersampleRatio));
    const auto [minEdge, maxEdge] = std::minmax(rawW, rawH);
    const TargetResolution res = ClampTargetResolution(
        static_cast<int>(std::round(static_cast<float>(maxEdge) * scale)),
        static_cast<int>(std::round(static_cast<float>(minEdge) * scale))
    );
    width = res.width;
    height = res.height;
    return true;
}

// -------------------- Live Native Aspect --------------------

float GetLiveNativeAspect() {
    return liveNativeAspect;
}

void ResetLiveNativeAspect() {
    liveNativeAspect = kAspect21_9;
}

// -------------------- Temporary Recording Short-Edge Override --------------------

void SetTemporaryTargetShortEdge(int shortEdge) {
    const int clamped = shortEdge <= 0 ? 0 : std::clamp(shortEdge, kMinRenderTargetEdge, kHardwareMaxTextureEdge);
    temporaryTargetShortEdge.store(clamped, std::memory_order_relaxed);
    log_write<kLog>(L"[vlsrp] Temporary target short edge -> {}\n", clamped);
}

void ClearTemporaryTargetShortEdge() {
    const int previous = temporaryTargetShortEdge.exchange(0, std::memory_order_relaxed);
    if (previous != 0) {
        log_write<kLog>(L"[vlsrp] Temporary target short edge cleared (was {})\n", previous);
    }
}

int GetTemporaryTargetShortEdge() {
    return temporaryTargetShortEdge.load(std::memory_order_relaxed);
}

} // namespace Render::VLSRP
