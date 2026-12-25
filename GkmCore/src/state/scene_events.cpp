/**
 * @file scene_events.cpp
 * @brief Hooks for Unity SceneManager to track scene loads, unloads, and engine boot readiness.
 *
 * Key Mechanisms:
 * - SceneManager Bridge: Intercepts Internal_SceneLoaded/Unloaded to maintain loaded scenes in State.
 * - Scene Name Lookup: Resolves Unity Scene handles via Scene.get_name.
 * - Live Scene Filtering: Ignores additive asset bundles containing "_live_" (Live state is tracked via Presenter).
 * - Boot Readiness: Marks game ready after Splash/Title to safely arm DXGI hooks.
 */

#include "state/state_core.hpp"
#include "state/lifecycle_state.hpp"
#include "state/adv_scene_probe.hpp"
#include "core/config/main.hpp"
#include "core/hook_engine.hpp"
#include "il2cpp/types.hpp"
#include "core/hook_registry.hpp"
#include "core/util/log.hpp"
#include <string>

namespace {

// ==================== Constants & Types ====================
constexpr bool kLog = true;

struct Scene {
    int m_Handle;
};

// ==================== IL2CPP Metadata Reflection ====================
il2cpp::AutoClass _clsScene{"Scene", "UnityEngine.SceneManagement", "UnityEngine.CoreModule"};
il2cpp::AutoMethod<void* (*)(Scene*, const MethodInfo*)> _fnSceneGetName{&_clsScene, "get_name"};
il2cpp::AutoClass _clsSceneManager{"SceneManager", "UnityEngine.SceneManagement", "UnityEngine.CoreModule"};
il2cpp::AutoMethod<Scene (*)(const MethodInfo*)> _fnGetActiveScene{&_clsSceneManager, "GetActiveScene"};

// ==================== Hook Declarations & Orig ====================
void SceneManager_InternalSceneLoaded_Hook(int sceneHandle, int loadSceneMode, const MethodInfo* method);
decltype(&SceneManager_InternalSceneLoaded_Hook) SceneManager_InternalSceneLoaded_Orig = nullptr;

void SceneManager_InternalSceneUnloaded_Hook(int sceneHandle, const MethodInfo* method);
decltype(&SceneManager_InternalSceneUnloaded_Hook) SceneManager_InternalSceneUnloaded_Orig = nullptr;

// ==================== Auto Registration ====================
AutoHookMethod _regSceneLoaded{
    &_clsSceneManager,
    "Internal_SceneLoaded",
    {"UnityEngine.SceneManagement.Scene", "UnityEngine.SceneManagement.LoadSceneMode"},
    SceneManager_InternalSceneLoaded_Hook,
    &SceneManager_InternalSceneLoaded_Orig,
    il2cpp::kStaticFlag
};

AutoHookMethod _regSceneUnloaded{
    &_clsSceneManager,
    "Internal_SceneUnloaded",
    {"UnityEngine.SceneManagement.Scene"},
    SceneManager_InternalSceneUnloaded_Hook,
    &SceneManager_InternalSceneUnloaded_Orig,
    il2cpp::kStaticFlag
};

// ==================== Implementation & Slices ====================

// -------------------- Scene Name Helpers --------------------

std::wstring GetSceneNameByHandle(int handle) {
    Scene scene{handle};
    if (void* nameStr = _fnSceneGetName(&scene, nullptr)) {
        const auto view = il2cpp::ManagedStringView(nameStr);
        if (!view.empty()) return std::wstring(view);
    }
    return {};
}

// -------------------- Scene Lifecycle Hooks --------------------

// UnityEngine.SceneManagement.SceneManager.Internal_SceneLoaded
void SceneManager_InternalSceneLoaded_Hook(int sceneHandle, int loadSceneMode, const MethodInfo* method) {
    const std::wstring sceneName = GetSceneNameByHandle(sceneHandle);
    log_write<kLog>(L"[events] Scene loaded: '{}' (handle={}, mode={})\n", sceneName, sceneHandle, loadSceneMode);

    if (sceneName.contains(L"_live_"))
        log_write<kLog>(L"[events] Scene name contains _live_; ignored for Live state\n");
    State::AddLoadedScene(sceneName);

    SceneManager_InternalSceneLoaded_Orig(sceneHandle, loadSceneMode, method);
    if (sceneName.starts_with(L"env_2d_adv") || sceneName.starts_with(L"env_3d_adv")) {
        State::AdvScene::Refresh2DState();
    }
    State::TryMarkGameReady(sceneName);
    State::SceneLoaded.publish(sceneName);
}

// UnityEngine.SceneManagement.SceneManager.Internal_SceneUnloaded
void SceneManager_InternalSceneUnloaded_Hook(int sceneHandle, const MethodInfo* method) {
    const std::wstring sceneName = GetSceneNameByHandle(sceneHandle);
    log_write<kLog>(L"[events] Scene unloaded: '{}' (handle={})\n", sceneName, sceneHandle);

    if (sceneName.contains(L"live_") || sceneName.contains(L"tln_live")) {
        log_write<kLog>(L"[events] Live scene unloaded: '{}', cleaning up Live references\n", sceneName);
        LifecycleState::ExitLive(nullptr);
    }

    State::RemoveLoadedScene(sceneName);
    SceneManager_InternalSceneUnloaded_Orig(sceneHandle, method);
    if (sceneName.starts_with(L"env_2d_adv") || sceneName.starts_with(L"env_3d_adv")) {
        State::AdvScene::Refresh2DState();
    }
}

// -------------------- Active Scene Sync & Subscriptions --------------------

void SyncCurrentScene() {
    const Scene scene = _fnGetActiveScene(nullptr);
    const std::wstring sceneName = GetSceneNameByHandle(scene.m_Handle);
    if (sceneName.empty()) {
        log_write<kLog>(L"[events] SyncCurrentScene: Current scene name is empty\n");
        return;
    }

    log_write<kLog>(L"[events] SyncCurrentScene: Current active scene is '{}'\n", sceneName);

    State::AddLoadedScene(sceneName);
    State::TryMarkGameReady(sceneName);
}

AutoInit _subF12Sync{[] {
    HookEngine::KeyDown.subscribe(
        [](const KeyEvent& e) {
            if (e.key == VK_F12 && !e.ctrl && !e.isRepeat && Config::enabled) {
                SyncCurrentScene();
            }
        },
        20
    );
}};

} // namespace
