/**
 * @file live_photo.cpp
 * @brief Live photo capture render pass aspect ratio adaptation and letterbox blit management.
 *
 * Key Mechanisms:
 * - Dual Blit Adaptation Modes: Supports crop mode (inner centering, 100% full-bleed) and clamp mode
 *   (GPU `TextureWrapMode.Clamp` edge-pixel gradient extension to preserve full frame without letterbox).
 * - Engine Blit Pass Constraint (`pass = -1`): When blitting without a custom material, `pass` must be `-1`
 *   to trigger `Internal-BlitCopy.shader` and upload scale/offset to `_MainTex_ST` (pass 0/1 produces black output).
 * - Target RT Resolution Clamping: Adjusts capture RenderTexture aspect and clamps max dimension to session
 * `maxResolution`.
 * - Stale RT Cache Invalidation: Destroys cached `MultiCapturePresenter._renderTexture` when aspect mode changes to
 * prevent dimension mismatch.
 */

#include "render/live_photo.hpp"
#include "render/coordinator.hpp"
#include "render/camera.hpp"
#include "render/vlsrp.hpp"
#include "state/state_core.hpp"
#include "state/lifecycle_state.hpp"
#include "core/config/main.hpp"
#include "core/hook_engine.hpp"
#include "il2cpp/types.hpp"
#include "il2cpp/unity/classes.hpp"
#include "il2cpp/unity/object.hpp"
#include "core/hook_registry.hpp"
#include "core/util/log.hpp"

#include <windows.h>
#include <algorithm>
#include <cmath>
#include <optional>

using unity::Vector2;

namespace Render::LivePhoto {
namespace {

// ==================== Constants & Types ====================
constexpr bool kLog = true;

// RenderTargetIdentifier managed layout (x64, sequential, exactly 40 bytes / 0x28)
struct RTI {
    int32_t m_Type; // +0x00 (BuiltinRenderTextureType)
    int32_t m_NameID; // +0x04
    int32_t m_InstanceID; // +0x08
    int32_t _padding1; // +0x0C
    void* m_BufferPtr; // +0x10 (IntPtr)
    int32_t m_MipLevel; // +0x18
    int32_t m_CubeFace; // +0x1C (CubemapFace)
    int32_t m_DepthSlice; // +0x20
    int32_t _padding2; // +0x24
};
static_assert(sizeof(RTI) == 0x28, "RTI layout must strictly match Unity RenderTargetIdentifier (40 bytes)");

struct CaptureTargetInfo {
    void* renderTexture = nullptr;
    int32_t width = 0;
    int32_t height = 0;
};

// ==================== IL2CPP Metadata Reflection ====================
using CmdPoolGet_t = void* (*)(const MethodInfo* method);
using CmdPoolRelease_t = void (*)(void* cmd, const MethodInfo* method);
using CmdBlitId_t = void (*)(
    void* cmd, void* src, void* dst, void* mat, int32_t pass, Vector2 scale, Vector2 offset, int32_t srcDepthSlice,
    int32_t dstDepthSlice, const MethodInfo* method
);
using CtxExecCmd_t = void (*)(void* ctx, void* cmd, const MethodInfo* method);
using FindObjFromId_t = void* (*)(int32_t instanceID, const MethodInfo* method);
using TexIntFn_t = int32_t (*)(void* tex, const MethodInfo* method);
using SetTexIntFn_t = void (*)(void* tex, int32_t val, const MethodInfo* method);
using RTReleaseFn_t = void (*)(void* tex, const MethodInfo* method);
using RTCreateFn_t = bool (*)(void* tex, const MethodInfo* method);
using RTI_OpImpl_t = void (*)(RTI* out, int32_t type, const MethodInfo* method);
using ActionInvoke_t = void (*)(void* action, const MethodInfo* method);
using DestroyObj_t = void (*)(void* obj, const MethodInfo* method);

il2cpp::AutoClass _clsCmdPool{"CommandBufferPool", "UnityEngine.Rendering", "Unity.RenderPipelines.Core.Runtime"};
il2cpp::AutoClass _clsCmdBuffer{"CommandBuffer", "UnityEngine.Rendering", "UnityEngine.CoreModule"};
il2cpp::AutoClass _clsSRC{"ScriptableRenderContext", "UnityEngine.Rendering", "UnityEngine.CoreModule"};
il2cpp::AutoClass _clsTexture{"Texture", "UnityEngine", "UnityEngine.CoreModule"};
il2cpp::AutoClass _clsRenderTexture{"RenderTexture", "UnityEngine", "UnityEngine.CoreModule"};
il2cpp::AutoClass _clsRTI{"RenderTargetIdentifier", "UnityEngine.Rendering", "UnityEngine.CoreModule"};
il2cpp::AutoClass _clsAction{"Action", "System", "mscorlib"};
il2cpp::AutoClass _clsVLCapture{"VLCapturePass", "VL.Rendering", "Unity.RenderPipelines.Universal.Runtime"};
il2cpp::AutoClass _clsCaptureCtrl{"PhotographyCaptureController", "Campus.Common.Photography", "Assembly-CSharp"};

il2cpp::AutoMethod<CmdPoolGet_t> _fnCmdPoolGet{&_clsCmdPool, "Get", 0};
il2cpp::AutoMethod<TexIntFn_t> _fnTexW{&_clsTexture, "get_width"};
il2cpp::AutoMethod<TexIntFn_t> _fnTexH{&_clsTexture, "get_height"};
il2cpp::AutoMethod<SetTexIntFn_t> _fnSetTexW{&_clsRenderTexture, "set_width", {"System.Int32"}};
il2cpp::AutoMethod<SetTexIntFn_t> _fnSetTexH{&_clsRenderTexture, "set_height", {"System.Int32"}};
il2cpp::AutoMethod<RTReleaseFn_t> _fnRTRelease{&_clsRenderTexture, "Release", 0};
il2cpp::AutoMethod<RTCreateFn_t> _fnRTCreate{&_clsRenderTexture, "Create", 0};
il2cpp::AutoMethod<ActionInvoke_t> _fnActionInvoke{&_clsAction, "Invoke"};
il2cpp::AutoMethod<DestroyObj_t> _fnDestroy{&unity::classes::Object, "Destroy", 1};
il2cpp::AutoMethod<RTI_OpImpl_t> _fnRTI_OpImplicit{
    &_clsRTI, "op_Implicit", {"UnityEngine.Rendering.BuiltinRenderTextureType"}
};
il2cpp::AutoMethod<CmdPoolRelease_t> _fnCmdPoolRelease{
    &_clsCmdPool, "Release", {"UnityEngine.Rendering.CommandBuffer"}
};
il2cpp::AutoMethod<CmdBlitId_t> _fnCmdBlitId{
    &_clsCmdBuffer,
    "Blit_Identifier",
    {"UnityEngine.Rendering.RenderTargetIdentifier&", "UnityEngine.Rendering.RenderTargetIdentifier&",
     "UnityEngine.Material", "System.Int32", "UnityEngine.Vector2", "UnityEngine.Vector2", "System.Int32",
     "System.Int32"}
};
il2cpp::AutoMethod<CtxExecCmd_t> _fnCtxExecCmd{
    &_clsSRC, "ExecuteCommandBuffer", {"UnityEngine.Rendering.CommandBuffer"}
};
il2cpp::AutoMethod<FindObjFromId_t> _fnFindObjFromID{
    &unity::classes::Object, "FindObjectFromInstanceID", {"System.Int32"}
};

il2cpp::AutoField _offTarget{&_clsVLCapture, "_target"};
il2cpp::AutoField _offOnCapture{&_clsVLCapture, "_onCapture"};
il2cpp::AutoField _offMultiCapturePresenter{&_clsCaptureCtrl, "_multiCapturePresenter"};
il2cpp::DynamicField _offRenderTexture{"_renderTexture"};

// ==================== Internal State ====================
PhotoOptions sessionOptions{};

// ==================== Hook Declarations & Orig ====================
void VLCapturePass_Execute_Hook(void* self, void* contextRaw, void* renderingData, const MethodInfo* method);
decltype(&VLCapturePass_Execute_Hook) VLCapturePass_Execute_Orig = nullptr;

// ==================== Auto Registration ====================
AutoHookMethod _regExec{
    &_clsVLCapture,
    "Execute",
    {"UnityEngine.Rendering.ScriptableRenderContext", "UnityEngine.Rendering.Universal.RenderingData&"},
    VLCapturePass_Execute_Hook,
    &VLCapturePass_Execute_Orig
};

// ==================== Implementation & Slices ====================

// -------------------- Blit Rendering Routines --------------------

// Blit_Identifier with pass=-1 applies UV transform src_uv = dest_uv * scale + offset.
// Crop computes scale <= 1.0 (inner cut); Clamp computes scale > 1.0 (edge pixel stretch).
void ApplyFittedBlit(
    void* self, void* contextRaw, float sourceAspect, float destAspect, int32_t destWidth, int32_t destHeight,
    bool isClamp
) {
    RTI camTargetRTI{};
    _fnRTI_OpImplicit(&camTargetRTI, 1, nullptr);

    RTI* dstRTI = _offTarget.Ptr<RTI>(self);

    Vector2 scale{1.0f, 1.0f};
    Vector2 offset{0.0f, 0.0f};

    if (isClamp ? (destAspect > sourceAspect) : (sourceAspect > destAspect)) {
        scale.x = destAspect / sourceAspect;
        offset.x = (1.0f - scale.x) * 0.5f;
    } else if (isClamp ? (destAspect < sourceAspect) : (sourceAspect < destAspect)) {
        scale.y = sourceAspect / destAspect;
        offset.y = (1.0f - scale.y) * 0.5f;
    }

    log_write<kLog>(
        L"[photo] {} srcAspect={:.4f} -> {}x{} (aspect={:.4f}) scale=({:.4f},{:.4f}) offset=({:.4f},{:.4f})\n",
        isClamp ? L"clamp" : L"crop", sourceAspect, destWidth, destHeight, destAspect, scale.x, scale.y, offset.x,
        offset.y
    );

    void* cmd = _fnCmdPoolGet(nullptr);
    if (!cmd) {
        log_write<kLog>(L"[photo] ERROR: CommandBufferPool::Get returned null, invoking onCapture fallback\n");
        if (void* onCapture = _offOnCapture.Ref(self)) _fnActionInvoke(onCapture, nullptr);
        return;
    }

    _fnCmdBlitId(cmd, &camTargetRTI, dstRTI, nullptr, -1, scale, offset, 0, 0, nullptr);
    _fnCtxExecCmd(&contextRaw, cmd, nullptr);
    _fnCmdPoolRelease(cmd, nullptr);

    if (void* onCapture = _offOnCapture.Ref(self)) _fnActionInvoke(onCapture, nullptr);
}

// -------------------- VLCapturePass Execute Hook --------------------

// Guards against stale RenderTexture instance IDs during rapid capture teardown.
std::optional<CaptureTargetInfo> TryInspectCaptureTarget(void* pass) {
    RTI* targetRTI = _offTarget.Ptr<RTI>(pass);
    if (!targetRTI || !targetRTI->m_InstanceID) return std::nullopt;

    __try {
        void* renderTexture = _fnFindObjFromID(targetRTI->m_InstanceID, nullptr);
        if (!renderTexture) return std::nullopt;
        return CaptureTargetInfo{
            .renderTexture = renderTexture,
            .width = _fnTexW(renderTexture, nullptr),
            .height = _fnTexH(renderTexture, nullptr),
        };
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        log_write<kLog>(L"[photo] EXCEPTION (read RT)\n");
        return std::nullopt;
    }
}

// VL.Rendering.VLCapturePass.Execute
void VLCapturePass_Execute_Hook(void* self, void* contextRaw, void* renderingData, const MethodInfo* method) {
    auto fallback = [&] {
        VLCapturePass_Execute_Orig(self, contextRaw, renderingData, method);
    };

    if (!LifecycleState::IsLiveActive()) {
        fallback();
        return;
    }

    float physAspect = State::GetPhysAspect();
    if (physAspect <= 0.01f || std::isnan(physAspect)) physAspect = 16.0f / 9.0f;
    const float baseAspect = VLSRP::GetLiveNativeAspect();
    const bool isExpanded = Camera::IsAspectEnabled();
    int rtWidth = 0;
    int rtHeight = 0;
    const float sourceAspect = (VLSRP::GetRenderTargetSize(rtWidth, rtHeight) && rtHeight > 0)
        ? (static_cast<float>(rtWidth) / static_cast<float>(rtHeight))
        : (isExpanded ? GetCurrentLiveTargetAspect() : baseAspect);
    const float desiredAspect = DetermineDesiredAspect(sourceAspect, physAspect);

    const auto targetInfo = TryInspectCaptureTarget(self);
    if (!targetInfo || targetInfo->width <= 0 || targetInfo->height <= 0) {
        fallback();
        return;
    }

    void* const renderTexture = targetInfo->renderTexture;
    int32_t destWidth = targetInfo->width;
    int32_t destHeight = targetInfo->height;
    float destAspect = static_cast<float>(destWidth) / destHeight;

    const auto photoOpts = GetOptions();
    const int fitMode = photoOpts.fitMode; // 0=Crop, 1=Clamp

    log_write<kLog>(
        L"[photo] Execute: expanded={} physAspect={:.4f} base={:.4f} sourceAspect={:.4f} desiredAspect={:.4f} RT={}x{} "
        L"(aspect={:.4f}) fitMode={}\n",
        isExpanded, physAspect, baseAspect, sourceAspect, desiredAspect, destWidth, destHeight, destAspect, fitMode
    );

    int32_t newWidth = destWidth;
    int32_t newHeight = destHeight;
    if (std::abs(destAspect - desiredAspect) > 0.01f) {
        if (fitMode == 0) {
            // Crop: shrink excess dimension for full-bleed.
            if (desiredAspect > destAspect) {
                newWidth = destWidth;
                newHeight = static_cast<int32_t>(std::round(destWidth / desiredAspect));
            } else {
                newHeight = destHeight;
                newWidth = static_cast<int32_t>(std::round(destHeight * desiredAspect));
            }
        } else {
            // Clamp: expand dimension to preserve 100% of screen.
            if (desiredAspect > destAspect) {
                newHeight = destHeight;
                newWidth = static_cast<int32_t>(std::round(destHeight * desiredAspect));
            } else {
                newWidth = destWidth;
                newHeight = static_cast<int32_t>(std::round(destWidth / desiredAspect));
            }
        }
    }

    // <= 0 disables the cap.
    const int32_t maxLimit = photoOpts.maxResolution;
    if (maxLimit > 0) {
        const int32_t maxEdge = std::max(newWidth, newHeight);
        if (maxEdge > maxLimit) {
            const float scale = static_cast<float>(maxLimit) / static_cast<float>(maxEdge);
            newWidth = static_cast<int32_t>(std::round(newWidth * scale));
            newHeight = static_cast<int32_t>(std::round(newHeight * scale));
        }
    }

    if (newWidth & 1) newWidth++;
    if (newHeight & 1) newHeight++;

    if (renderTexture && newWidth > 0 && newHeight > 0 && (newWidth != destWidth || newHeight != destHeight)) {
        _fnRTRelease(renderTexture, nullptr);
        _fnSetTexW(renderTexture, newWidth, nullptr);
        _fnSetTexH(renderTexture, newHeight, nullptr);
        _fnRTCreate(renderTexture, nullptr);
        log_write<kLog>(
            L"[photo] Converged RT: {}x{} -> {}x{} (desiredAspect={:.4f}, fitMode={}, maxLimit={})\n", destWidth,
            destHeight, newWidth, newHeight, desiredAspect, fitMode, maxLimit
        );
        destWidth = newWidth;
        destHeight = newHeight;
        destAspect = static_cast<float>(destWidth) / destHeight;
    }

    if (std::abs(destAspect - sourceAspect) <= 0.005f) {
        log_write<kLog>(
            L"[photo] Skip fit (destAspect={:.4f} matches sourceAspect={:.4f}), fallback to default blit\n", destAspect,
            sourceAspect
        );
        fallback();
        return;
    }

    ApplyFittedBlit(self, contextRaw, sourceAspect, destAspect, destWidth, destHeight, fitMode != 0);
}

// -------------------- Capture Texture Reset & Subscriptions --------------------

void ResetCaptureTexture() {
    void* controller = unity::FindFirstObject(&_clsCaptureCtrl);
    if (!controller) {
        log_write<kLog>(L"[photo] ResetCaptureTexture: PhotographyCaptureController not found\n");
        return;
    }

    void* multiCapturePresenter = _offMultiCapturePresenter.Ref(controller);
    if (!multiCapturePresenter) {
        log_write<kLog>(L"[photo] ResetCaptureTexture: MultiCapturePresenter is null\n");
        return;
    }

    void** renderTexturePtr = _offRenderTexture.Ptr<void*>(multiCapturePresenter);
    if (renderTexturePtr && *renderTexturePtr) {
        void* oldRenderTexture = *renderTexturePtr;
        *renderTexturePtr = nullptr;
        log_write<kLog>(L"[photo] Reset MultiCapturePresenter._renderTexture {:p} -> null\n", oldRenderTexture);
        _fnDestroy(oldRenderTexture, nullptr);
    }
}

AutoInit _subPhotoLiveExpand{[] {
    LiveExpandModeChanged.subscribe([](LiveExpandMode) { ResetCaptureTexture(); });
    HookEngine::ConfigChanged.subscribe([] { ResetCaptureTexture(); });
}};

} // namespace

// ==================== Public API ====================

PhotoOptions GetOptions() {
    return sessionOptions;
}

void SetOptions(int ratio, int fitMode, int maxResolution) {
    if (sessionOptions.ratio == ratio && sessionOptions.fitMode == fitMode &&
        sessionOptions.maxResolution == maxResolution) {
        return;
    }
    sessionOptions.ratio = ratio;
    sessionOptions.fitMode = fitMode;
    sessionOptions.maxResolution = maxResolution;
    ResetCaptureTexture();
}

AspectMode ResolveAspectMode(float physAspect) {
    switch (sessionOptions.ratio) {
    case 1:
        return AspectMode::Lock16_9;
    case 2:
        return AspectMode::Lock21_9;
    case 3:
        return AspectMode::FollowScreen;
    default:
        break;
    }

    using enum LiveExpandMode;
    switch (Config::LiveExpandMode) {
    case Native:
        return AspectMode::Native;
    case Lock16_9:
        return AspectMode::Lock16_9;
    case Lock21_9:
        return AspectMode::Lock21_9;
    case Fill:
        if (!(physAspect > 0.01f)) physAspect = 16.0f / 9.0f;
        return (physAspect >= 2.05f) ? AspectMode::Lock21_9 : AspectMode::Lock16_9;
    }
    return AspectMode::Native;
}

int GetEffectiveRatio() {
    switch (ResolveAspectMode(State::GetPhysAspect())) {
    case AspectMode::Lock16_9:
        return 1;
    case AspectMode::Lock21_9:
        return 2;
    case AspectMode::FollowScreen:
        return 3;
    default:
        return (VLSRP::GetLiveNativeAspect() >= 2.05f) ? 2 : 1;
    }
}

float DetermineDesiredAspect(float sourceAspect, float physAspect) {
    switch (ResolveAspectMode(physAspect)) {
    case AspectMode::Lock16_9:
        return 16.0f / 9.0f;
    case AspectMode::Lock21_9:
        return 2.35f;
    case AspectMode::FollowScreen:
        return sourceAspect;
    default:
        return VLSRP::GetLiveNativeAspect();
    }
}

} // namespace Render::LivePhoto
