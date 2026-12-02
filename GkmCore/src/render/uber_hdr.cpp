/**
 * @file uber_hdr.cpp
 * @brief Shared VLPostProcessPass/UberPost HDR interception and ARGBHalf replay substrate.
 *
 * Key Mechanisms:
 * - Unified Hook Boundary: Owns the single MinHook detours on VLPostProcessPass.Render,
 *   Blitter.BlitCameraTexture (5/7 args), and RenderingUtils.FinalBlit for all consumers.
 * - Multi-Consumer Dispatch: Supports independent continuous (video) and one-shot (photo)
 *   ARGBHalf replay targets on the same frame without buffer contention.
 */

#include "render/uber_hdr.hpp"

#include "core/hook_registry.hpp"
#include "core/util/log.hpp"
#include "il2cpp/api.hpp"
#include "il2cpp/registry.hpp"
#include "il2cpp/types.hpp"
#include "il2cpp/unity/classes.hpp"
#include "il2cpp/unity/types.hpp"
#include "state/state_core.hpp"

#include <d3d11.h>
#include <windows.h>

#include <atomic>
#include <cstdint>

namespace Render::UberHdr {
namespace {

// ==================== Constants & Types ====================

constexpr bool kLog = true;

// HideFlags.HideAndDontSave (HideInHierarchy | NotEditable | DontSaveInEditor | DontSaveInBuild | DontUnloadUnusedAsset)
constexpr int32_t kHideAndDontSave = 61;

using InstanceVoidFn_t = void (*)(void*, const MethodInfo*);
using InstanceBoolFn_t = bool (*)(void*, const MethodInfo*);
using InstancePtrFn_t = void* (*)(void*, const MethodInfo*);
using InstanceBoolFromPtrFn_t = bool (*)(void*, void*, const MethodInfo*);
using InstanceVoidFromPtrFn_t = void (*)(void*, void*, const MethodInfo*);
using InstanceVoidFromIntFn_t = void (*)(void*, int32_t, const MethodInfo*);
using StaticVoidFromPtrFn_t = void (*)(void*, const MethodInfo*);
using StaticPtrFromPtrFn_t = void* (*)(void*, const MethodInfo*);
using RTCtor4Fn_t = void (*)(void*, int32_t, int32_t, int32_t, int32_t, const MethodInfo*);

struct PinnedKeyword {
    void* str = nullptr;
    void* gcHandle = nullptr;
};

struct LinearMaterialCache {
    void* material = nullptr;
    void* gcHandle = nullptr;
    void* lastShader = nullptr;
};

// ==================== IL2CPP Metadata Reflection ====================

il2cpp::AutoClass _clsVLPostPass{
    "VLPostProcessPass", "VL.Rendering.Internal", "Unity.RenderPipelines.Universal.Runtime"
};
il2cpp::AutoClass _clsPostPass{
    "PostProcessPass", "UnityEngine.Rendering.Universal", "Unity.RenderPipelines.Universal.Runtime"
};
il2cpp::AutoClass _clsMaterialLib{
    "MaterialLibrary", "UnityEngine.Rendering.Universal", "Unity.RenderPipelines.Universal.Runtime", "PostProcessPass"
};
il2cpp::AutoClass _clsMaterial{"Material", "UnityEngine", "UnityEngine.CoreModule"};
il2cpp::AutoClass _clsRenderTexture{"RenderTexture", "UnityEngine", "UnityEngine.CoreModule"};
il2cpp::AutoClass _clsTexture{"Texture", "UnityEngine", "UnityEngine.CoreModule"};
il2cpp::AutoClass _clsRTHandle{"RTHandle", "UnityEngine.Rendering", "Unity.RenderPipelines.Core.Runtime"};
il2cpp::AutoClass _clsRTHandles{"RTHandles", "UnityEngine.Rendering", "Unity.RenderPipelines.Core.Runtime"};
il2cpp::AutoClass _clsGCHandle{"GCHandle", "System.Runtime.InteropServices", "mscorlib"};
il2cpp::AutoClass _clsBlitter{"Blitter", "UnityEngine.Rendering", "Unity.RenderPipelines.Core.Runtime"};
il2cpp::AutoClass _clsRenderingUtils{
    "RenderingUtils", "UnityEngine.Rendering.Universal", "Unity.RenderPipelines.Universal.Runtime"
};

il2cpp::AutoField _offPostMaterials{&_clsPostPass, "m_Materials"};
il2cpp::AutoField _offMatUber{&_clsMaterialLib, "uber"};

il2cpp::AutoMethod<InstanceVoidFromPtrFn_t> _fnMatCtorFromMat{&_clsMaterial, ".ctor", {"UnityEngine.Material"}};
il2cpp::AutoMethod<InstancePtrFn_t> _fnMatGetShader{&_clsMaterial, "get_shader", 0};
il2cpp::AutoMethod<InstanceVoidFromPtrFn_t> _fnMatCopyProps{&_clsMaterial, "CopyPropertiesFromMaterial", 1};
il2cpp::AutoMethod<InstancePtrFn_t> _fnMatGetKeywords{&_clsMaterial, "get_shaderKeywords", 0};
il2cpp::AutoMethod<InstanceVoidFromPtrFn_t> _fnMatSetKeywords{&_clsMaterial, "set_shaderKeywords", 1};
il2cpp::AutoMethod<InstanceBoolFromPtrFn_t> _fnMatIsKeywordEnabled{&_clsMaterial, "IsKeywordEnabled", {"System.String"}};
il2cpp::AutoMethod<InstanceVoidFromPtrFn_t> _fnMatDisableKeyword{&_clsMaterial, "DisableKeyword", {"System.String"}};

il2cpp::AutoMethod<InstancePtrFn_t> _fnRTHandleRT{&_clsRTHandle, "get_rt", 0};
il2cpp::AutoMethod<InstanceVoidFn_t> _fnRTHandleRelease{&_clsRTHandle, "Release", 0};
il2cpp::AutoMethod<StaticPtrFromPtrFn_t> _fnRTHandlesAlloc{&_clsRTHandles, "Alloc", {"UnityEngine.RenderTexture"}};
il2cpp::AutoMethod<RTCtor4Fn_t> _fnRTCtor4{
    &_clsRenderTexture, ".ctor", {"System.Int32", "System.Int32", "System.Int32", "UnityEngine.RenderTextureFormat"}
};
il2cpp::AutoMethod<InstanceBoolFn_t> _fnRTCreate{&_clsRenderTexture, "Create", 0};
il2cpp::AutoMethod<InstanceVoidFn_t> _fnRTRelease{&_clsRenderTexture, "Release", 0};
il2cpp::AutoMethod<InstancePtrFn_t> _fnTexNativePtr{&_clsTexture, "GetNativeTexturePtr", 0};
il2cpp::AutoMethod<StaticVoidFromPtrFn_t> _fnObjectDestroy{&unity::classes::Object, "Destroy", 1};
il2cpp::AutoMethod<InstanceVoidFromIntFn_t> _fnObjectSetHideFlags{&unity::classes::Object, "set_hideFlags", 1};
il2cpp::AutoMethod<StaticPtrFromPtrFn_t> _fnGCHandleAlloc{&_clsGCHandle, "Alloc", {"System.Object"}};
il2cpp::AutoMethod<StaticVoidFromPtrFn_t> _fnGCHandleFree{&_clsGCHandle, "FreeHandle", {"System.IntPtr"}};

// ==================== Internal State ====================

thread_local void* activeUberMaterial = nullptr;
thread_local bool wantContinuousThisFrame = false;
thread_local bool wantOneShotThisFrame = false;
thread_local bool capturedContinuousThisPass = false;
thread_local bool capturedOneShotThisPass = false;

PinnedKeyword kwGamma20Pin{};
PinnedKeyword kwLinearToSrgbPin{};
LinearMaterialCache linearMat{};

std::atomic<const UberConsumer*> continuousConsumer{nullptr};
std::atomic<const UberConsumer*> oneShotConsumer{nullptr};

// ==================== Hook Declarations & Orig ====================

void VLPostPass_Render_Hook(void* self, void* cmd, void* renderingData, const MethodInfo* method);
decltype(&VLPostPass_Render_Hook) VLPostPass_Render_Orig = nullptr;

void Blitter_Blit5_Hook(void* cmd, void* source, void* dest, void* material, int32_t pass, const MethodInfo* method);
decltype(&Blitter_Blit5_Hook) Blitter_Blit5_Orig = nullptr;

void Blitter_Blit7_Hook(
    void* cmd, void* source, void* dest, int32_t loadAction, int32_t storeAction, void* material, int32_t pass,
    const MethodInfo* method
);
decltype(&Blitter_Blit7_Hook) Blitter_Blit7_Orig = nullptr;

void RenderingUtils_FinalBlit_Hook(
    void* cmd, void* cameraData, void* source, void* dest, int32_t loadAction, int32_t storeAction, void* material,
    int32_t pass, const MethodInfo* method
);
decltype(&RenderingUtils_FinalBlit_Hook) RenderingUtils_FinalBlit_Orig = nullptr;

// ==================== Auto Registration ====================

AutoHookMethod _regVLPostPassRender{&_clsVLPostPass, "Render", 2, VLPostPass_Render_Hook, &VLPostPass_Render_Orig};

AutoHookMethod _regBlitterBlit5{
    &_clsBlitter,
    "BlitCameraTexture",
    {"UnityEngine.Rendering.CommandBuffer", "UnityEngine.Rendering.RTHandle", "UnityEngine.Rendering.RTHandle",
     "UnityEngine.Material", "System.Int32"},
    Blitter_Blit5_Hook,
    &Blitter_Blit5_Orig
};

AutoHookMethod _regBlitterBlit7{
    &_clsBlitter,
    "BlitCameraTexture",
    {"UnityEngine.Rendering.CommandBuffer", "UnityEngine.Rendering.RTHandle", "UnityEngine.Rendering.RTHandle",
     "UnityEngine.Rendering.RenderBufferLoadAction", "UnityEngine.Rendering.RenderBufferStoreAction",
     "UnityEngine.Material", "System.Int32"},
    Blitter_Blit7_Hook,
    &Blitter_Blit7_Orig
};

AutoHookMethod _regRenderingUtilsFinalBlit{
    &_clsRenderingUtils, "FinalBlit", 8, RenderingUtils_FinalBlit_Hook, &RenderingUtils_FinalBlit_Orig
};

// ==================== Implementation & Slices ====================

// -------------------- Blit Dispatch --------------------

void* EnsureKeywordString(PinnedKeyword& slot, const char* utf8) {
    if (slot.str) return slot.str;
    il2cpp::String* const managed = il2cpp::NewString(utf8);
    if (!managed) return nullptr;
    slot.gcHandle = _fnGCHandleAlloc(managed, nullptr);
    slot.str = managed;
    return slot.str;
}

void ReleaseLinearMaterial() {
    if (linearMat.material && unity::GetNativePtr(linearMat.material)) {
        _fnObjectDestroy(linearMat.material, nullptr);
    }
    if (linearMat.gcHandle) {
        _fnGCHandleFree(linearMat.gcHandle, nullptr);
    }
    linearMat = {};
}

void* ResolveLinearUberMaterial(void* material) {
    if (!material || !unity::GetNativePtr(material)) return material;

    void* const kwGamma20 = EnsureKeywordString(kwGamma20Pin, "_GAMMA_20");
    void* const kwLinearToSrgb = EnsureKeywordString(kwLinearToSrgbPin, "_LINEAR_TO_SRGB_CONVERSION");
    const bool hasGamma20 = kwGamma20 && _fnMatIsKeywordEnabled(material, kwGamma20, nullptr);
    const bool hasLinearToSrgb = kwLinearToSrgb && _fnMatIsKeywordEnabled(material, kwLinearToSrgb, nullptr);
    if (!hasGamma20 && !hasLinearToSrgb) {
        return material;
    }

    void* const sourceShader = _fnMatGetShader(material, nullptr);
    const bool cloneAlive = linearMat.material && unity::GetNativePtr(linearMat.material) != nullptr &&
                            linearMat.lastShader == sourceShader;
    if (!cloneAlive) {
        ReleaseLinearMaterial();
        void* const cloned = il2cpp::NewObject(_clsMaterial.klass);
        if (!cloned) return material;
        _fnMatCtorFromMat(cloned, material, nullptr);
        if (!unity::GetNativePtr(cloned)) {
            _fnObjectDestroy(cloned, nullptr);
            return material;
        }
        _fnObjectSetHideFlags(cloned, kHideAndDontSave, nullptr);
        linearMat.gcHandle = _fnGCHandleAlloc(cloned, nullptr);
        linearMat.material = cloned;
        linearMat.lastShader = sourceShader;
    }

    // CopyPropertiesFromMaterial is still needed after Material(Material) to copy runtime textures (_InternalLut).
    _fnMatCopyProps(linearMat.material, material, nullptr);
    void* const keywords = _fnMatGetKeywords(material, nullptr);
    _fnMatSetKeywords(linearMat.material, keywords, nullptr);

    if (hasGamma20) _fnMatDisableKeyword(linearMat.material, kwGamma20, nullptr);
    if (hasLinearToSrgb) _fnMatDisableKeyword(linearMat.material, kwLinearToSrgb, nullptr);

    static bool loggedClone = false;
    if (!loggedClone) {
        loggedClone = true;
        log_write<kLog>(
            L"[uber_hdr] cloning UberPost replay material to strip non-linear keywords (gamma20={}, linearToSrgb={})\n",
            hasGamma20, hasLinearToSrgb
        );
    }
    return linearMat.material;
}

void DispatchUberBlit(void* cmd, void* sourceHandle, void* destHandle, void* material, int32_t passIndex) {
    const bool needCont = wantContinuousThisFrame && !capturedContinuousThisPass;
    const bool needShot = wantOneShotThisFrame && !capturedOneShotThisPass;
    if (!needCont && !needShot) return;
    if (!material || material != activeUberMaterial || !sourceHandle) return;

    const RenderTargetInfo sourceInfo = InspectRTHandle(sourceHandle);
    int width = static_cast<int>(sourceInfo.width);
    int height = static_cast<int>(sourceInfo.height);
    if (width <= 0 || height <= 0) {
        const RenderTargetInfo destInfo = InspectRTHandle(destHandle);
        width = static_cast<int>(destInfo.width);
        height = static_cast<int>(destInfo.height);
    }
    if (width <= 0 || height <= 0) return;

    void* const replayMaterial = ResolveLinearUberMaterial(material);

    if (needCont) {
        if (auto* const consumer = continuousConsumer.load(std::memory_order_acquire);
            consumer && consumer->onUberPost) {
            consumer->onUberPost(cmd, sourceHandle, replayMaterial, passIndex, sourceInfo, width, height);
        }
        capturedContinuousThisPass = true;
    }

    if (needShot) {
        if (auto* const consumer = oneShotConsumer.load(std::memory_order_acquire); consumer && consumer->onUberPost) {
            consumer->onUberPost(cmd, sourceHandle, replayMaterial, passIndex, sourceInfo, width, height);
        }
        capturedOneShotThisPass = true;
    }
}

// -------------------- Hook Implementations --------------------

// UnityEngine.Rendering.Blitter.BlitCameraTexture
void Blitter_Blit5_Hook(void* cmd, void* source, void* dest, void* material, int32_t pass, const MethodInfo* method) {
    DispatchUberBlit(cmd, source, dest, material, pass);
    Blitter_Blit5_Orig(cmd, source, dest, material, pass, method);
}

// UnityEngine.Rendering.Blitter.BlitCameraTexture
void Blitter_Blit7_Hook(
    void* cmd, void* source, void* dest, int32_t loadAction, int32_t storeAction, void* material, int32_t pass,
    const MethodInfo* method
) {
    DispatchUberBlit(cmd, source, dest, material, pass);
    Blitter_Blit7_Orig(cmd, source, dest, loadAction, storeAction, material, pass, method);
}

// UnityEngine.Rendering.Universal.RenderingUtils.FinalBlit
void RenderingUtils_FinalBlit_Hook(
    void* cmd, void* cameraData, void* source, void* dest, int32_t loadAction, int32_t storeAction, void* material,
    int32_t pass, const MethodInfo* method
) {
    DispatchUberBlit(cmd, source, dest, material, pass);
    RenderingUtils_FinalBlit_Orig(cmd, cameraData, source, dest, loadAction, storeAction, material, pass, method);
}

// VL.Rendering.Internal.VLPostProcessPass.Render
void VLPostPass_Render_Hook(void* self, void* cmd, void* renderingData, const MethodInfo* method) {
    if (!State::IsD3D11()) {
        VLPostPass_Render_Orig(self, cmd, renderingData, method);
        return;
    }

    auto* const cont = continuousConsumer.load(std::memory_order_acquire);
    auto* const shot = oneShotConsumer.load(std::memory_order_acquire);
    const bool wantCont = cont && cont->shouldCaptureFrame && cont->shouldCaptureFrame();
    const bool wantShot = shot && shot->shouldCaptureFrame && shot->shouldCaptureFrame();

    if (wantCont || wantShot) {
        void* const materialLib = _offPostMaterials.Ref<void>(self);
        activeUberMaterial = materialLib ? _offMatUber.Ref<void>(materialLib) : nullptr;
        wantContinuousThisFrame = wantCont;
        wantOneShotThisFrame = wantShot;
        capturedContinuousThisPass = false;
        capturedOneShotThisPass = false;
    }

    VLPostPass_Render_Orig(self, cmd, renderingData, method);

    if (wantCont || wantShot) {
        capturedContinuousThisPass = false;
        capturedOneShotThisPass = false;
        wantContinuousThisFrame = false;
        wantOneShotThisFrame = false;
        activeUberMaterial = nullptr;
    }

    if (shot && shot->onFrameTick) {
        shot->onFrameTick();
    }
}

// Scene transitions can rebuild the backing D3D11 texture even while the pinned managed RT survives.
bool RefreshSlotNativeTexture(CaptureSlot& slot) {
    if (!unity::GetNativePtr(slot.renderTexture)) return false;
    void* const native = _fnTexNativePtr(slot.renderTexture, nullptr);
    if (!native) return false;
    D3D11_TEXTURE2D_DESC desc{};
    if (!TryReadTextureDesc(native, desc)) return false;
    const bool formatOk =
        desc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT || desc.Format == DXGI_FORMAT_R16G16B16A16_TYPELESS;
    if (!formatOk || desc.Width != static_cast<UINT>(slot.width) || desc.Height != static_cast<UINT>(slot.height) ||
        desc.SampleDesc.Count != 1 || desc.MipLevels != 1 || desc.ArraySize != 1) {
        return false;
    }
    slot.nativeTexture = native;
    return true;
}

} // namespace

// ==================== Public API ====================

bool TryReadTextureDesc(void* nativeTexture, D3D11_TEXTURE2D_DESC& desc) {
    if (!nativeTexture || !State::IsD3D11()) return false;
    // SEH guards against D3D11 pointers torn down asynchronously by Unity on scene exit.
    __try {
        static_cast<ID3D11Texture2D*>(nativeTexture)->GetDesc(&desc);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void SetContinuousConsumer(const UberConsumer* consumer) {
    continuousConsumer.store(consumer, std::memory_order_release);
}

void SetOneShotConsumer(const UberConsumer* consumer) {
    oneShotConsumer.store(consumer, std::memory_order_release);
}

RenderTargetInfo InspectRTHandle(void* rtHandle) {
    RenderTargetInfo info{};
    if (!rtHandle) return info;
    // SEH guards against transient URP RTHandle teardown across scene transitions.
    __try {
        info.renderTexture = _fnRTHandleRT(rtHandle, nullptr);
        if (!info.renderTexture) return info;
        info.nativeTexture = _fnTexNativePtr(info.renderTexture, nullptr);
        D3D11_TEXTURE2D_DESC desc{};
        if (TryReadTextureDesc(info.nativeTexture, desc)) {
            info.width = desc.Width;
            info.height = desc.Height;
            info.dxgiFormat = static_cast<uint32_t>(desc.Format);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return info;
}

bool EnsureCaptureSlot(CaptureSlot& slot, int width, int height) {
    if (width <= 0 || height <= 0 || !State::IsD3D11()) return false;
    if (slot.renderTexture && slot.rtHandle && slot.width == width && slot.height == height &&
        RefreshSlotNativeTexture(slot)) {
        return true;
    }

    ReleaseCaptureSlot(slot);

    void* const renderTexture = il2cpp::NewObject(_clsRenderTexture.klass);
    if (!renderTexture) return false;

    // RenderTextureFormat.ARGBHalf = 2 preserves HDR highlights before SDR tonemapping.
    _fnRTCtor4(renderTexture, width, height, 0, 2, nullptr);
    if (!_fnRTCreate(renderTexture, nullptr)) {
        _fnObjectDestroy(renderTexture, nullptr);
        return false;
    }

    void* const rtHandle = _fnRTHandlesAlloc(renderTexture, nullptr);
    if (!rtHandle) {
        _fnRTRelease(renderTexture, nullptr);
        _fnObjectDestroy(renderTexture, nullptr);
        return false;
    }

    // Pin managed objects so Boehm GC cannot collect them across frames.
    slot.rtGcHandle = _fnGCHandleAlloc(renderTexture, nullptr);
    slot.handleGcHandle = _fnGCHandleAlloc(rtHandle, nullptr);
    slot.renderTexture = renderTexture;
    slot.rtHandle = rtHandle;
    slot.nativeTexture = _fnTexNativePtr(renderTexture, nullptr);
    slot.width = width;
    slot.height = height;
    slot.ready = false;
    return true;
}

void ReleaseCaptureSlot(CaptureSlot& slot) {
    // The backing texture may already be gone with its Live scene; never touch a dead handle.
    const bool alive = unity::GetNativePtr(slot.renderTexture) != nullptr;
    if (slot.rtHandle && alive) {
        _fnRTHandleRelease(slot.rtHandle, nullptr);
    }
    if (alive) {
        _fnRTRelease(slot.renderTexture, nullptr);
        _fnObjectDestroy(slot.renderTexture, nullptr);
    }
    if (slot.rtGcHandle) {
        _fnGCHandleFree(slot.rtGcHandle, nullptr);
    }
    if (slot.handleGcHandle) {
        _fnGCHandleFree(slot.handleGcHandle, nullptr);
    }
    slot = {};
}

bool ReplayBlit(void* cmd, void* sourceHandle, void* destRTHandle, void* material, int32_t passIndex) {
    if (!cmd || !sourceHandle || !destRTHandle || !material) return false;
    // RenderBufferLoadAction.DontCare = 2, RenderBufferStoreAction.Store = 0.
    Blitter_Blit7_Orig(cmd, sourceHandle, destRTHandle, 2, 0, material, passIndex, nullptr);
    return true;
}

} // namespace Render::UberHdr
