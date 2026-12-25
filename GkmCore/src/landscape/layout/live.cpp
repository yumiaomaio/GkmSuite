/**
 * @file live.cpp
 * @brief Live UI layout adaptation, updating AspectRatioFitter components for widescreen.
 *
 * Key Mechanisms:
 * - AspectRatioFitter Override: Dynamically locates enabled AspectRatioFitters in Live scenes
 *   and sets their aspect ratio to targetAspect when LiveExpand is active.
 * - Snapshot Restoration: Stores original aspect ratios in SnapshotMap for clean recovery on exit.
 */

#include "render/coordinator.hpp"
#include "state/lifecycle_state.hpp"
#include "core/config/main.hpp"
#include "core/hook_registry.hpp"
#include "core/util/log.hpp"
#include "core/util/snapshot_map.hpp"
#include "il2cpp/unity/object.hpp"
#include "il2cpp/unity/transform.hpp"

#include <windows.h>
#include <cmath>
#include <unordered_set>

namespace {

// ==================== Constants & Types ====================
constexpr bool kLog = true;

using GetActiveSelfFn_t = bool (*)(void* self, const MethodInfo* method);
using GetEnabledFn_t = bool (*)(void* self, const MethodInfo* method);
using GetAspectModeFn_t = int (*)(void* self, const MethodInfo* method);
using GetAspectRatioFn_t = float (*)(void* self, const MethodInfo* method);
using SetAspectRatioFn_t = void (*)(void* self, float value, const MethodInfo* method);

// ==================== IL2CPP Metadata Reflection ====================
il2cpp::AutoClass _clsAspectFitter{"AspectRatioFitter", "UnityEngine.UI", "UnityEngine.UI"};

il2cpp::AutoMethod<GetActiveSelfFn_t> _fnGetActiveSelf{&unity::classes::GameObject, "get_activeSelf"};
il2cpp::AutoMethod<GetEnabledFn_t> _fnGetEnabled{&unity::classes::Behaviour, "get_enabled"};
il2cpp::AutoMethod<GetAspectModeFn_t> _fnGetAspectMode{&_clsAspectFitter, "get_aspectMode"};
il2cpp::AutoMethod<GetAspectRatioFn_t> _fnGetAspectRatio{&_clsAspectFitter, "get_aspectRatio"};
il2cpp::AutoMethod<SetAspectRatioFn_t> _fnSetAspectRatio{&_clsAspectFitter, "set_aspectRatio", {"System.Single"}};

// ==================== Internal State ====================
SnapshotMap<float> origFitterAspect;

// ==================== Implementation & Slices ====================

// -------------------- Component Helpers --------------------

bool IsNativeLiveAspect(float aspect) {
    return std::abs(aspect - Render::kAspect21_9) < 0.05f || std::abs(aspect - Render::kAspect16_9) < 0.03f;
}

bool IsComponentActiveAndEnabled(void* component) {
    if (!component) return false;
    if (_fnGetAspectMode(component, nullptr) == 0) return false;
    if (!_fnGetEnabled(component, nullptr)) return false;
    void* gameObject = unity::GetGameObject(component);
    if (gameObject && !_fnGetActiveSelf(gameObject, nullptr)) return false;
    return true;
}

__declspec(noinline) bool RestoreAspectRatioSafely(void* fitter, float aspect) {
    __try {
        if (!unity::GetNativePtr(fitter)) return false;
        _fnSetAspectRatio(fitter, aspect, nullptr);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// -------------------- Apply / Restore & Subscription --------------------

void Restore() {
    origFitterAspect.Restore(
        [](void* fitter, float& aspect) -> bool {
            if (!RestoreAspectRatioSafely(fitter, aspect)) {
                log_write<kLog>(
                    L"[live] Restore skipped: AspectRatioFitter {:p} invalid or access violation\n", fitter
                );
                return false;
            }
            log_write<kLog>(L"[live] Restored AspectRatioFitter {:p} aspect to {:.4f}\n", fitter, aspect);
            return true;
        },
        true
    );
    origFitterAspect.Clear();
}

void Apply() {
    if (!LifecycleState::IsLiveActive()) return;
    if (Config::LiveExpandMode == Render::LiveExpandMode::Native) {
        Restore();
        return;
    }
    const float targetAspect = Render::GetCurrentLiveTargetAspect();
    if (targetAspect <= 1.0f) return;

    std::unordered_set<void*> activeFitters;
    for (void* fitter : unity::FindAllObjects(&_clsAspectFitter)) {
        if (!IsComponentActiveAndEnabled(fitter)) continue;
        activeFitters.insert(fitter);

        const float currentAspect = _fnGetAspectRatio(fitter, nullptr);
        if (IsNativeLiveAspect(currentAspect) || origFitterAspect.Contains(fitter)) {
            if (std::abs(currentAspect - targetAspect) <= 0.01f) continue;
            origFitterAspect.SaveIfMissing(fitter, currentAspect);
            _fnSetAspectRatio(fitter, targetAspect, nullptr);
            log_write<kLog>(
                L"[live] Widescreen AspectRatioFitter {:p} aspect {:.4f}->{:.4f}\n", fitter, currentAspect, targetAspect
            );
        }
    }

    origFitterAspect.Prune([&](void* fitter, float&) -> bool {
        if (!activeFitters.contains(fitter)) return false;
        const float currentAspect = _fnGetAspectRatio(fitter, nullptr);
        if (std::abs(currentAspect - targetAspect) > 0.01f && !IsNativeLiveAspect(currentAspect)) {
            log_write<kLog>(
                L"[live] AspectRatioFitter {:p} aspect changed by game to {:.4f}, removing override.\n", fitter,
                currentAspect
            );
            return false;
        }
        return true;
    });
}

AutoInit _subLiveLayout{[] {
    Render::LiveLayoutSync.subscribe([](Render::LiveSyncAction action) {
        if (action == Render::LiveSyncAction::Apply) {
            Apply();
        } else {
            Restore();
        }
    });
}};

} // namespace
