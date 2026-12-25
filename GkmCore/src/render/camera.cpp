/**
 * @file camera.cpp
 * @brief 3D Camera aspect ratio override and physical focal length compensation.
 *
 * Key Mechanisms:
 * - Camera Aspect Override: Hooks Camera.get_aspect and applies targetAspect to "Game3DManager"
 *   to eliminate 3D viewport pillarboxing.
 * - Focal Length Compensation: Scales Camera.set_focalLength_Injected based on (baseAspect / targetAspect)
 *   and LiveFocalStrength to keep character framing natural under wide FOV.
 * - SEH Protection & Restoration: Guards native camera invocations with __try/__except to prevent
 *   crashes during scene unload, and calls ResetAspect on exit to return control to Unity.
 */

#include "render/camera.hpp"
#include "render/coordinator.hpp"
#include "il2cpp/unity/object.hpp"
#include "core/hook_registry.hpp"
#include "core/util/log.hpp"

#include <windows.h>
#include <atomic>
#include <cmath>

namespace Render::Camera {
namespace {

// ==================== Constants & Types ====================
constexpr bool kLog = true;

// ==================== IL2CPP Metadata Reflection ====================
using ResetAspect_t = void (*)(void* self, const MethodInfo* method);
using SetAspect_t = void (*)(void* self, float aspect, const MethodInfo* method);

il2cpp::AutoMethod<ResetAspect_t> _fnResetAspect{&unity::classes::Camera, "ResetAspect"};
il2cpp::AutoMethod<SetAspect_t> _fnSetAspect{&unity::classes::Camera, "set_aspect", {"System.Single"}};

// ==================== Internal State ====================
std::atomic camHookEnabled{false};

void* lastFocalCam = nullptr;
float lastOrigFocal = 0.0f;
float lastLoggedScale = -1.0f;

// ==================== Hook Declarations & Orig ====================
float Camera_GetAspect_Hook(void* self, const MethodInfo* method);
decltype(&Camera_GetAspect_Hook) Camera_GetAspect_Orig = nullptr;

void Camera_SetFocalLen_Hook(void* self, float value);
decltype(&Camera_SetFocalLen_Hook) Camera_SetFocalLen_Orig = nullptr;

// ==================== Auto Registration ====================
AutoHookMethod _regCameraGetAspect{
    &unity::classes::Camera, "get_aspect", 0, Camera_GetAspect_Hook, &Camera_GetAspect_Orig
};

AutoHookIcall _regCameraFocalLen{
    "UnityEngine.Camera::set_focalLength_Injected(System.IntPtr,System.Single)", Camera_SetFocalLen_Hook,
    &Camera_SetFocalLen_Orig
};

// ==================== Implementation & Slices ====================

// -------------------- Camera Aspect Override --------------------

float ComputeOverriddenAspect(void* self, float origAspect, float targetAspect) {
    if (camHookEnabled.load(std::memory_order_relaxed) && unity::GetNativePtr(self) &&
        unity::GetName(self) == L"Game3DManager" && std::abs(origAspect - targetAspect) > 0.01f) {
        _fnSetAspect(self, targetAspect, nullptr);
        log_write<kLog && kVerboseLog>(L"[cam] get_aspect override: {:.4f}->{:.4f}\n", origAspect, targetAspect);
        return targetAspect;
    }
    return origAspect;
}

// UnityEngine.Camera.get_aspect
float Camera_GetAspect_Hook(void* self, const MethodInfo* method) {
    const float origAspect = Camera_GetAspect_Orig(self, method);
    if (!camHookEnabled.load(std::memory_order_relaxed)) return origAspect;
    const float targetAspect = ResolveCameraTargetAspect();
    if (targetAspect <= 1.0f) return origAspect;
    return ComputeOverriddenAspect(self, origAspect, targetAspect);
}

// -------------------- Physical Camera Focal Compensation --------------------

// UnityEngine.Camera.set_focalLength_Injected
void Camera_SetFocalLen_Hook(void* self, float value) {
    lastFocalCam = self;
    lastOrigFocal = value;
    float compensatedValue = value;

    const FocalPolicy policy = ResolveFocalPolicy(camHookEnabled.load(std::memory_order_relaxed));
    if (policy.scale > 0.01f && !policy.srcName.empty()) {
        compensatedValue = value / policy.scale;
        if (std::abs(policy.scale - lastLoggedScale) > 0.001f) {
            lastLoggedScale = policy.scale;
            log_write<kLog>(
                L"[cam] {} focalLen compensation: scale={:.3f} (base={:.4f}, target={:.4f})\n", policy.srcName,
                policy.scale, policy.baseAspect, policy.targetAspect
            );
        }
    } else {
        lastLoggedScale = -1.0f;
    }
    Camera_SetFocalLen_Orig(self, compensatedValue);
}

// -------------------- SEH Wrappers & Restoration --------------------

__declspec(noinline) void CallResetAspectSeh(void* camera) {
    __try {
        _fnResetAspect(camera, nullptr);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

__declspec(noinline) bool TryApplyFocalLenSeh(void* camera, float origFocal) {
    __try {
        Camera_SetFocalLen_Hook(camera, origFocal);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void SafeRestoreCam(void* camera) {
    if (!camera) return;

    CallResetAspectSeh(camera);
    log_write<kLog && kVerboseLog>(L"[cam] restore cam={:p} name='{}' reset to default\n", camera, unity::GetName(camera));
}

bool IsLiveNativeCamera(void* nativeCam) {
    if (!nativeCam) return false;
    for (void* camera : unity::FindAllObjects(&unity::classes::Camera, true)) {
        if (unity::GetNativePtr(camera) == nativeCam) return true;
    }
    return false;
}

} // namespace

// ==================== Public API ====================

void SetAspectEnabled(bool enabled) {
    camHookEnabled.store(enabled, std::memory_order_relaxed);
}

bool IsAspectEnabled() {
    return camHookEnabled.load(std::memory_order_relaxed);
}

void ApplyAspect() {
    const float targetAspect = ResolveCameraTargetAspect();
    if (targetAspect <= 1.0f) return;

    for (void* camera : unity::FindAllObjects(&unity::classes::Camera)) {
        if (!camera) continue;
        if (unity::GetName(camera) == L"Game3DManager") {
            _fnSetAspect(camera, targetAspect, nullptr);
            log_write<kLog && kVerboseLog>(L"[cam] ApplyAspect override: ->{:.4f}\n", targetAspect);
        }
    }
}

void RestoreAspect() {
    for (void* camera : unity::FindAllObjects(&unity::classes::Camera)) {
        if (!camera) continue;
        if (unity::GetName(camera) == L"Game3DManager") {
            SafeRestoreCam(camera);
        }
    }
}

void RefreshFocalLen() {
    if (!lastFocalCam || lastOrigFocal <= 0.0f) return;
    if (!IsLiveNativeCamera(lastFocalCam) || !TryApplyFocalLenSeh(lastFocalCam, lastOrigFocal)) {
        ClearFocalCam();
    }
}

void SyncLiveAspectAndFocal(bool enabled) {
    SetAspectEnabled(enabled);
    if (enabled) {
        ApplyAspect();
    } else {
        RestoreAspect();
    }
    lastLoggedScale = -1.0f;
    RefreshFocalLen();
}

void ClearFocalCam() {
    lastFocalCam = nullptr;
    lastOrigFocal = 0.0f;
    lastLoggedScale = -1.0f;
}

} // namespace Render::Camera
