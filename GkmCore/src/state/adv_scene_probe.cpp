/**
 * @file adv_scene_probe.cpp
 * @brief Runtime probe detecting whether the active vertical ADV scene uses a 2D background.
 *
 * Key Mechanisms:
 * - Lazy Dirty-Flagged Scan: Inspects active vertical EnvironmentManager backgrounds
 *   (falling back to RawImage textures named env_2d_adv*) and caches the result until invalidated.
 * - Mid-ADV Change Notification: Hooks EnvironmentManager/BackgroundData/AssetBundleSceneLoader
 *   transitions and publishes Scene2DChanged when 2D status flips while Adv2DExpand is disabled.
 */

#include "state/adv_scene_probe.hpp"
#include "state/lifecycle_state.hpp"
#include "core/config/main.hpp"
#include "core/hook_registry.hpp"
#include "core/util/log.hpp"
#include "il2cpp/unity/object.hpp"
#include "il2cpp/unity/transform.hpp"

#include <cstdint>
#include <unordered_set>

namespace State::AdvScene {
namespace {

// ==================== Constants & Types ====================
constexpr bool kLog = true;
constexpr int32_t kVerticalEngineType = 1;

using RawImageGetTexFn_t = void* (*)(void* self, const MethodInfo* method);
using GetEngineFn_t = void* (*)(void* self, const MethodInfo* method);
using GetActiveFn_t = bool (*)(void* self, const MethodInfo* method);

// ==================== IL2CPP Metadata Reflection ====================
il2cpp::AutoClass _clsRawImage{"RawImage", "UnityEngine.UI", "UnityEngine.UI"};
il2cpp::AutoClass _clsAbstractMgr{"AbstractManager", "Uguiss", "Uguiss.Runtime"};
il2cpp::AutoClass _clsAdvEngine{"ADVEngine", "Campus.ADV", "ADV.Runtime"};
il2cpp::AutoClass _clsEnvMgr{"EnvironmentManager", "Campus.ADV", "ADV.Runtime"};
il2cpp::AutoClass _clsBgData{"BackgroundData", "Campus.ADV", "ADV.Runtime", "EnvironmentManager"};
il2cpp::AutoClass _clsSceneLoader{"AssetBundleSceneLoader", "Campus.Common", "campus-submodule.Runtime"};

il2cpp::AutoMethod<RawImageGetTexFn_t> _fnRawImageGetTex{&_clsRawImage, "get_texture"};
il2cpp::AutoMethod<GetEngineFn_t> _fnGetEngine{&_clsAbstractMgr, "get_Engine", 0};
il2cpp::AutoMethod<GetActiveFn_t> _fnGetActiveInHierarchy{&unity::classes::GameObject, "get_activeInHierarchy", 0};

il2cpp::AutoField _offEngineType{&_clsAdvEngine, "_engineType"};
il2cpp::AutoField _offEnvCurrentBg{&_clsEnvMgr, "_currentBackground"};
il2cpp::AutoField _offBgLoader{&_clsBgData, "_loader"};
il2cpp::AutoField _offBgPrefab{&_clsBgData, "_prefab"};
il2cpp::AutoField _offBgRoot{&_clsBgData, "_root"};
il2cpp::AutoField _offBgImageContainer{&_clsBgData, "_imageContainer"};
il2cpp::AutoField _offLoaderSceneName{&_clsSceneLoader, "<SceneName>k__BackingField"};

// ==================== Internal State ====================
std::unordered_set<void*> clearedEnvs;
bool cached2DScene = false;
bool is2DSceneDirty = true;

// ==================== Hook Declarations & Orig ====================
void EnvMgr_AddPrefabBackground_Hook(void* self, void* id, void* prefab, const MethodInfo* method);
decltype(&EnvMgr_AddPrefabBackground_Hook) EnvMgr_AddPrefabBackground_Orig = nullptr;

void EnvMgr_SetBackground_Hook(void* self, void* id, bool isSeek, const MethodInfo* method);
decltype(&EnvMgr_SetBackground_Hook) EnvMgr_SetBackground_Orig = nullptr;

void EnvMgr_OnClear_Hook(void* self, const MethodInfo* method);
decltype(&EnvMgr_OnClear_Hook) EnvMgr_OnClear_Orig = nullptr;

void SceneLoader_SetActiveCurrentScene_Hook(void* self, const MethodInfo* method);
decltype(&SceneLoader_SetActiveCurrentScene_Hook) SceneLoader_SetActiveCurrentScene_Orig = nullptr;

void BgData_SetActive_Hook(void* self, void* path, bool active, const MethodInfo* method);
decltype(&BgData_SetActive_Hook) BgData_SetActive_Orig = nullptr;

// ==================== Auto Registration ====================
AutoHookMethod _regEnvMgrAddPrefabBg{
    &_clsEnvMgr,
    "AddPrefabBackground",
    {"System.String", "UnityEngine.GameObject"},
    EnvMgr_AddPrefabBackground_Hook,
    &EnvMgr_AddPrefabBackground_Orig
};
AutoHookMethod _regEnvMgrSetBg{
    &_clsEnvMgr,
    "SetBackground",
    {"System.String", "System.Boolean"},
    EnvMgr_SetBackground_Hook,
    &EnvMgr_SetBackground_Orig
};
AutoHookMethod _regEnvMgrOnClear{&_clsEnvMgr, "OnClear", 0, EnvMgr_OnClear_Hook, &EnvMgr_OnClear_Orig};
AutoHookMethod _regSceneLoaderSetActive{
    &_clsSceneLoader, "SetActiveCurrentScene", 0, SceneLoader_SetActiveCurrentScene_Hook,
    &SceneLoader_SetActiveCurrentScene_Orig
};
AutoHookMethod _regBgDataSetActive{
    &_clsBgData, "SetActive", {"System.String", "System.Boolean"}, BgData_SetActive_Hook, &BgData_SetActive_Orig
};

// ==================== Implementation & Slices ====================

// -------------------- 2D Scene Detection --------------------

bool IsComponentActiveInHierarchy(void* component) {
    void* go = unity::GetGameObject(component);
    return go && _fnGetActiveInHierarchy(go, nullptr);
}

int32_t ReadEngineType(void* manager) {
    void* engine = _fnGetEngine(manager, nullptr);
    if (!unity::IsInstanceOf(engine, &_clsAdvEngine)) return -1;
    return _offEngineType.Read<int32_t>(engine);
}

bool IsBackgroundData2D(void* bgData) {
    if (!bgData) return false;
    if (unity::GetNativePtr(_offBgImageContainer.Ref(bgData))) return true;
    if (void* prefab = _offBgPrefab.Ref(bgData); unity::GetNativePtr(prefab)) {
        if (unity::GetName(prefab).starts_with(L"env_2d_adv")) return true;
    }
    if (void* root = _offBgRoot.Ref(bgData); unity::GetNativePtr(root)) {
        if (unity::GetName(root).starts_with(L"env_2d_adv")) return true;
    }
    if (void* loader = _offBgLoader.Ref(bgData); unity::GetNativePtr(loader)) {
        if (il2cpp::ManagedStringView(_offLoaderSceneName.Ref(loader)).starts_with(L"env_2d_adv")) return true;
    }
    return false;
}

bool ScanFor2DScene() {
    bool foundActiveVerticalEnv = false;
    for (void* envMgr : unity::FindAllObjects(&_clsEnvMgr)) {
        if (!envMgr || ReadEngineType(envMgr) != kVerticalEngineType || !IsComponentActiveInHierarchy(envMgr)) continue;
        foundActiveVerticalEnv = true;
        if (clearedEnvs.contains(envMgr)) continue;
        if (IsBackgroundData2D(_offEnvCurrentBg.Ref(envMgr))) return true;
    }
    if (foundActiveVerticalEnv) return false;

    for (void* rawImage : unity::FindAllObjects(&_clsRawImage)) {
        if (!rawImage) continue;
        if (void* tex = _fnRawImageGetTex(rawImage, nullptr)) {
            if (unity::GetName(tex).starts_with(L"env_2d_adv")) return true;
        }
    }
    return false;
}

void OnBackgroundChanged() {
    const bool prev = cached2DScene;
    is2DSceneDirty = true;
    if (Config::Adv2DExpand || !LifecycleState::IsAdvActive() || LifecycleState::IsLiveActive()) return;

    const bool next = Is2D();
    if (next != prev) {
        log_write<kLog>(L"[adv] 2D scene changed mid-ADV: {} -> {}\n", prev, next);
        Scene2DChanged.publish();
    }
}

// -------------------- Background Lifecycle Hooks --------------------

// Campus.ADV.EnvironmentManager.AddPrefabBackground
void EnvMgr_AddPrefabBackground_Hook(void* self, void* id, void* prefab, const MethodInfo* method) {
    clearedEnvs.erase(self);
    EnvMgr_AddPrefabBackground_Orig(self, id, prefab, method);
    OnBackgroundChanged();
}

// Campus.ADV.EnvironmentManager.SetBackground
void EnvMgr_SetBackground_Hook(void* self, void* id, bool isSeek, const MethodInfo* method) {
    clearedEnvs.erase(self);
    EnvMgr_SetBackground_Orig(self, id, isSeek, method);
    OnBackgroundChanged();
}

// Campus.ADV.EnvironmentManager.OnClear
void EnvMgr_OnClear_Hook(void* self, const MethodInfo* method) {
    clearedEnvs.insert(self);
    EnvMgr_OnClear_Orig(self, method);
    OnBackgroundChanged();
}

// Campus.Common.AssetBundleSceneLoader.SetActiveCurrentScene
void SceneLoader_SetActiveCurrentScene_Hook(void* self, const MethodInfo* method) {
    SceneLoader_SetActiveCurrentScene_Orig(self, method);
    if (LifecycleState::IsAdvActive() && !LifecycleState::IsLiveActive()) {
        OnBackgroundChanged();
    }
}

// Campus.ADV.EnvironmentManager.BackgroundData.SetActive
void BgData_SetActive_Hook(void* self, void* path, bool active, const MethodInfo* method) {
    BgData_SetActive_Orig(self, path, active, method);
    OnBackgroundChanged();
}

AutoInit _subAdv2DCache{[] {
    // Priority 20 ensures stale 2D cache is invalidated before Render::Coordinator (10) evaluates scene entry.
    LifecycleState::SceneChanged.subscribe(
        [](bool, bool isAdv) {
            is2DSceneDirty = true;
            if (!isAdv) {
                cached2DScene = false;
                clearedEnvs.clear();
            }
        },
        20
    );
}};

} // namespace

// ==================== Public API ====================

bool Is2D() {
    if (is2DSceneDirty) {
        cached2DScene = ScanFor2DScene();
        is2DSceneDirty = false;
    }
    return cached2DScene;
}

void Refresh2DState() {
    OnBackgroundChanged();
}

} // namespace State::AdvScene
