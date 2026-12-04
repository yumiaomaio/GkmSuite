/**
 * @file camera.cpp
 * @brief 3D Camera aspect ratio override and physical focal length compensation.
 *
 * Key Mechanisms:
 * - Camera Aspect Override: Hooks Camera.get_aspect and applies targetAspect to "Game3DManager"
 *   to eliminate 3D viewport pillarboxing.
 * - Focal Length Compensation: Scales Camera.set_focalLength_Injected based on (baseAspect / physAspect)
 *   and LiveFocalStrength to keep character framing natural under wide FOV.
 * - SEH Protection & Restoration: Guards native camera invocations with __try/__except to prevent
 *   crashes during scene unload, and calls ResetAspect on exit to return control to Unity.
 */

#include "render/camera.hpp"
#include "render/coordinator.hpp"
#include "state/state_core.hpp"
#include "state/lifecycle_state.hpp"
#include "core/config/main.hpp"
#include "render/vlsrp.hpp"
#include "core/util/snapshot_map.hpp"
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
SnapshotMap<float> origCameraAspects;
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

void StoreAspect(void* camera, float value) {
    if (value > 1.0f) return;
    origCameraAspects.Save(camera, value);
}

float ComputeOverriddenAspect(void* self, float origAspect, float targetAspect) {
    if (camHookEnabled.load(std::memory_order_relaxed) && unity::GetNativePtr(self) &&
        unity::GetName(self) == L"Game3DManager" && std::abs(origAspect - targetAspect) > 0.01f) {
        StoreAspect(self, origAspect);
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
    const float targetAspect = LifecycleState::IsLiveActive() ? GetCurrentLiveTargetAspect() : State::GetPhysAspect();
    if (targetAspect <= 1.0f) return origAspect;
    return ComputeOverriddenAspect(self, origAspect, targetAspect);
}

// -------------------- Physical Camera Focal Compensation --------------------
// Vertical FOV compensation for Unity Physical Camera when widescreen bars are removed:
//   newFL = origFL / (1.0 + (baseAspect / targetAspect - 1.0) * live_focal_strength)

// UnityEngine.Camera.set_focalLength_Injected
void Camera_SetFocalLen_Hook(void* self, float value) {
    lastFocalCam = self;
    lastOrigFocal = value;
    float compensatedValue = value;

    if (LifecycleState::IsLiveActive() && camHookEnabled.load(std::memory_order_relaxed) &&
        Config::LiveFocalStrength > 0.001f) {
        const float targetAspect = GetCurrentLiveTargetAspect();
        if (targetAspect > 1.01f) {
            const float baseAspect = VLSRP::GetLiveNativeAspect();
            const float scale = 1.0f + (baseAspect / targetAspect - 1.0f) * Config::LiveFocalStrength;
            if (scale > 0.01f) {
                compensatedValue = value / scale;
                if (std::abs(scale - lastLoggedScale) > 0.001f) {
                    lastLoggedScale = scale;
                    log_write<kLog>(
                        L"[cam] focalLen compensation: scale={:.3f} (base={:.4f}, target={:.4f})\n", scale, baseAspect,
                        targetAspect
                    );
                }
            }
        }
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

__declspec(noinline) float ReadAspectSeh(float (*fn)(void*, const MethodInfo*), void* camera) {
    float aspect = 0.0f;
    __try {
        aspect = fn(camera, nullptr);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return aspect;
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

} // namespace

// ==================== Public API ====================

void SetAspectEnabled(bool enabled) {
    camHookEnabled.store(enabled, std::memory_order_relaxed);
}

bool IsAspectEnabled() {
    return camHookEnabled.load(std::memory_order_relaxed);
}

void ApplyAspect() {
    const float targetAspect = LifecycleState::IsLiveActive() ? GetCurrentLiveTargetAspect() : State::GetPhysAspect();
    if (targetAspect <= 1.0f) return;

    for (void* camera : unity::FindAllObjects(&unity::classes::Camera)) {
        if (!camera) continue;
        if (unity::GetName(camera) == L"Game3DManager") {
            StoreAspect(camera, ReadAspectSeh(Camera_GetAspect_Orig, camera));
            _fnSetAspect(camera, targetAspect, nullptr);
            log_write<kLog && kVerboseLog>(L"[cam] ApplyAspect override: ->{:.4f}\n", targetAspect);
        }
    }
}

void RestoreAspect(bool clearState) {
    auto saved = origCameraAspects.Take();
    if (!clearState) {
        for (const auto& [camera, aspect] : saved) {
            origCameraAspects.Save(camera, aspect);
        }
    }

    for (void* camera : unity::FindAllObjects(&unity::classes::Camera)) {
        if (!camera) continue;
        if (unity::GetName(camera) == L"Game3DManager") {
            SafeRestoreCam(camera);
        }
    }
}

void RefreshFocalLen() {
    if (lastFocalCam && lastOrigFocal > 0.0f) {
        if (!TryApplyFocalLenSeh(lastFocalCam, lastOrigFocal)) {
            lastFocalCam = nullptr;
        }
    }
}

void SyncLiveAspectAndFocal(bool enabled) {
    SetAspectEnabled(enabled);
    if (enabled) {
        ApplyAspect();
    } else {
        RestoreAspect(true);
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
