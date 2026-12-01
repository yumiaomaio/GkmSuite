/**
 * @file sweat.cpp
 * @brief Live performance sweat highlight and particle drop suppression.
 *
 * Key Mechanisms:
 * - 3-Level Control: Level 0 (natural), Level 1 (suppresses skin specular highlights via set_SweatWeight),
 *   Level 2 (suppresses highlights and disables ParticleSystem drop emissions).
 * - Non-Destructive Hot-Switching: Switches via LiveBar or config UI at runtime, restoring cached
 *   weights and reviving particle systems when re-enabled.
 */

#include "features/live/sweat.hpp"
#include "core/config/main.hpp"
#include "core/hook_engine.hpp"
#include "core/hook_registry.hpp"
#include "core/util/log.hpp"
#include "il2cpp/unity/object.hpp"
#include "il2cpp/unity/transform.hpp"
#include "state/lifecycle_state.hpp"

#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace Live::Sweat {
namespace {

// ==================== Constants & Types ====================
constexpr bool kLog = true;
using SweatMode = Config::Enums::LiveSweatRemove;

// ==================== IL2CPP Metadata Reflection ====================
using ParticleSystemSetEmission_t = void (*)(void* self, bool value, const MethodInfo* method);
using ParticleSystemStopBool_t = void (*)(void* self, bool withChildren, const MethodInfo* method);
using ParticleSystemClearBool_t = void (*)(void* self, bool withChildren, const MethodInfo* method);
using ParticleSystemPlayBool_t = void (*)(void* self, bool withChildren, const MethodInfo* method);

il2cpp::AutoClass _clsParticleSystem{"ParticleSystem", "UnityEngine", "UnityEngine.ParticleSystemModule"};
il2cpp::AutoClass _clsVirtualActorCtrl{"CampusVirtualActorController", "Campus.Common", "campus-submodule.Runtime"};
il2cpp::AutoClass _clsActorCtrl{"CampusActorController", "Campus.Common", "campus-submodule.Runtime"};

il2cpp::AutoMethod<ParticleSystemSetEmission_t> _fnParticleSystemSetEnableEmission{
    &_clsParticleSystem, "set_enableEmission", {"System.Boolean"}
};
il2cpp::AutoMethod<ParticleSystemStopBool_t> _fnParticleSystemStop{&_clsParticleSystem, "Stop", {"System.Boolean"}};
il2cpp::AutoMethod<ParticleSystemClearBool_t> _fnParticleSystemClear{&_clsParticleSystem, "Clear", {"System.Boolean"}};
il2cpp::AutoMethod<ParticleSystemPlayBool_t> _fnParticleSystemPlay{&_clsParticleSystem, "Play", {"System.Boolean"}};

// ==================== Internal State ====================
std::unordered_map<void*, bool> sweatParticleCache;
std::unordered_set<void*> sweatParticles;
std::unordered_map<void*, float> actorWeights;
std::unordered_map<void*, float> virtualActorWeights;
// Tracks last applied mode to filter unrelated ConfigChanged notifications.
SweatMode appliedSweatMode = SweatMode::Off;

// ==================== Hook Declarations & Orig ====================
void VirtualActor_SetSweatWeight_Hook(void* self, float value, const MethodInfo* method);
decltype(&VirtualActor_SetSweatWeight_Hook) VirtualActor_SetSweatWeight_Orig = nullptr;

void ActorController_SetSweatWeight_Hook(void* self, float value, const MethodInfo* method);
decltype(&ActorController_SetSweatWeight_Hook) ActorController_SetSweatWeight_Orig = nullptr;

void ParticleSystem_Simulate4_Hook(
    void* self, float time, bool withChildren, bool restart, bool fixedTimeStep, const MethodInfo* method
);
decltype(&ParticleSystem_Simulate4_Hook) ParticleSystem_Simulate4_Orig = nullptr;

// ==================== Auto Registration ====================
AutoHookMethod _regVASweat{
    &_clsVirtualActorCtrl,
    "set_SweatWeight",
    {"System.Single"},
    VirtualActor_SetSweatWeight_Hook,
    &VirtualActor_SetSweatWeight_Orig
};

AutoHookMethod _regACSweat{
    &_clsActorCtrl,
    "set_SweatWeight",
    {"System.Single"},
    ActorController_SetSweatWeight_Hook,
    &ActorController_SetSweatWeight_Orig
};

AutoHookMethod _regPSSim{
    &_clsParticleSystem,
    "Simulate",
    {"System.Single", "System.Boolean", "System.Boolean", "System.Boolean"},
    ParticleSystem_Simulate4_Hook,
    &ParticleSystem_Simulate4_Orig
};

// ==================== Implementation & Slices ====================

// -------------------- Sweat Detection Helpers --------------------

std::wstring GetGameObjectPath(void* component) {
    void* gameObject = unity::GetGameObject(component);
    if (!gameObject) return std::wstring(unity::GetName(component));

    auto path = std::wstring(unity::GetName(gameObject));
    void* transform = unity::GetGameObjectTransform(gameObject);
    if (!transform) return path;

    for (void* parentTransform = unity::GetParent(transform); parentTransform;
         parentTransform = unity::GetParent(parentTransform)) {
        const std::wstring_view name = unity::GetName(unity::GetGameObject(parentTransform));
        if (!name.empty()) {
            path.insert(0, 1, L'/');
            path.insert(0, name);
        }
    }
    return path;
}

bool IsSweatParticle(void* particleSystem) {
    if (!particleSystem) return false;

    if (auto it = sweatParticleCache.find(particleSystem); it != sweatParticleCache.end()) return it->second;

    const std::wstring_view name = unity::GetName(particleSystem);
    const std::wstring path = GetGameObjectPath(particleSystem);

    const bool matched = name.contains(L"sweat") || path.contains(L"sweat");
    sweatParticleCache[particleSystem] = matched;
    return matched;
}

SweatMode GetLiveSweatMode() {
    if (!LifecycleState::IsLiveActive()) return SweatMode::Off;
    return Config::LiveSweatRemove;
}

// -------------------- Sweat Hooks --------------------

// Campus.Common.CampusVirtualActorController.set_SweatWeight
void VirtualActor_SetSweatWeight_Hook(void* self, float value, const MethodInfo* method) {
    if (self) virtualActorWeights[self] = value;
    VirtualActor_SetSweatWeight_Orig(self, GetLiveSweatMode() != SweatMode::Off ? 0.0f : value, method);
}

// Campus.Common.CampusActorController.set_SweatWeight
void ActorController_SetSweatWeight_Hook(void* self, float value, const MethodInfo* method) {
    if (self) actorWeights[self] = value;
    ActorController_SetSweatWeight_Orig(self, GetLiveSweatMode() != SweatMode::Off ? 0.0f : value, method);
}

// UnityEngine.ParticleSystem.Simulate
void ParticleSystem_Simulate4_Hook(
    void* self, float time, bool withChildren, bool restart, bool fixedTimeStep, const MethodInfo* method
) {
    if (IsSweatParticle(self)) {
        sweatParticles.insert(self);
        if (GetLiveSweatMode() == SweatMode::Full) {
            _fnParticleSystemSetEnableEmission(self, false, nullptr);
            _fnParticleSystemStop(self, true, nullptr);
            _fnParticleSystemClear(self, true, nullptr);
            return;
        }
    }
    ParticleSystem_Simulate4_Orig(self, time, withChildren, restart, fixedTimeStep, method);
}

// -------------------- Hot-Switching & State Flush --------------------

void ApplyLiveSweatMode(SweatMode mode) {
    log_write<kLog>(
        L"[sweat] Applying LiveSweat level {}: {} actors, {} virtual actors, {} sweat particle systems\n",
        static_cast<int>(mode), actorWeights.size(), virtualActorWeights.size(), sweatParticles.size()
    );

    __try {
        for (auto& [actor, origWeight] : actorWeights) {
            const float target = (mode != SweatMode::Off) ? 0.0f : origWeight;
            ActorController_SetSweatWeight_Orig(actor, target, nullptr);
        }
        for (auto& [vactor, origWeight] : virtualActorWeights) {
            const float target = (mode != SweatMode::Off) ? 0.0f : origWeight;
            VirtualActor_SetSweatWeight_Orig(vactor, target, nullptr);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        log_write<kLog>(L"[sweat] EXCEPTION during SweatWeight proactive flush\n");
    }

    __try {
        if (mode != SweatMode::Full) {
            for (void* particleSystem : sweatParticles) {
                _fnParticleSystemSetEnableEmission(particleSystem, true, nullptr);
                _fnParticleSystemPlay(particleSystem, true, nullptr);
            }
        } else {
            for (void* particleSystem : sweatParticles) {
                _fnParticleSystemSetEnableEmission(particleSystem, false, nullptr);
                _fnParticleSystemStop(particleSystem, true, nullptr);
                _fnParticleSystemClear(particleSystem, true, nullptr);
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        log_write<kLog>(L"[sweat] EXCEPTION during ParticleSystem flush\n");
    }
}

AutoInit _subLiveSweatControls{[] {
    appliedSweatMode = Config::LiveSweatRemove;

    HookEngine::ConfigChanged.subscribe([] {
        const SweatMode configured = Config::LiveSweatRemove;
        if (configured == appliedSweatMode) return;
        appliedSweatMode = configured;
        if (LifecycleState::IsLiveActive()) {
            ApplyLiveSweatMode(configured);
        }
        Changed.publish(configured);
    });

    LifecycleState::SceneChanged.subscribe([](bool isLive, bool) {
        if (!isLive) {
            sweatParticleCache.clear();
            sweatParticles.clear();
            actorWeights.clear();
            virtualActorWeights.clear();
        }
    });
}};

} // namespace

// ==================== Public API ====================

void SetMode(Mode mode, bool save) {
    const Mode previous = Config::LiveSweatRemove;
    Config::LiveSweatRemove = mode;
    if (save) Config::SaveConfig();

    if (LifecycleState::IsLiveActive()) {
        ApplyLiveSweatMode(mode);
    }
    appliedSweatMode = mode;
    if (mode != previous) {
        Changed.publish(mode);
    }
    // Persisted changes still notify the config-driven subsystems; temporary overrides stay local.
    if (save) HookEngine::ConfigChanged.publish();
    log_write<kLog>(L"[sweat] SetMode: {} (save={})\n", static_cast<int>(mode), save);
}

void Cycle(bool save) {
    Mode next = Mode::Off;
    switch (GetMode()) {
    case Mode::Off:
        next = Mode::SuppressFace;
        break;
    case Mode::SuppressFace:
        next = Mode::Full;
        break;
    case Mode::Full:
        next = Mode::Off;
        break;
    }
    SetMode(next, save);
}

Mode GetMode() {
    return GetLiveSweatMode();
}

} // namespace Live::Sweat
