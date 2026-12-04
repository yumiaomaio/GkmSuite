/**
 * @file adv.cpp
 * @brief ADV UI widescreen adaptation, transition cover stretching, and 3:4 mask bypass.
 *
 * Key Mechanisms:
 * - 4:3 Baseline Projection: Vanilla vertical ADV assumes a 4:3 (0.75 aspect) canvas. In
 *   widescreen, stretches Render Target and fade covers (_mainCover, _contentCover,
 *   _messageCover, _uiCover, _contentIrisShotView) by (physAspect / 0.75) to fill the screen.
 * - 3:4 Container Mask Bypass (Game 3.4.0+): Prefabs place a stencil Mask + opaque white
 *   backing RawImage (m_ShowMaskGraphic=false) on _contentRoot, _root, and _playerControlRoot.
 *   Both Mask and its companion RawImage are disabled together (preventing an opaque white
 *   center quad) while ADVAspectFitter keeps dialogue and UI anchors centered.
 * - Active Vertical UIManager Selection: Enumerates active/inactive UIManagers, filters out
 *   Horizontal (0) engines, and prefers active instances over Stop()-deactivated leftovers.
 * - Non-Destructive State Restoration & SEH Defense: Snapshots pre-stretch scales and
 *   Mask/RawImage enabled states in SnapshotMap with SEH guards against destroyed UI nodes.
 */

#include "landscape/layout/adv.hpp"
#include "state/state_core.hpp"
#include "state/lifecycle_state.hpp"
#include "render/coordinator.hpp"
#include "il2cpp/unity/object.hpp"
#include "il2cpp/unity/transform.hpp"
#include "core/config/main.hpp"
#include "core/hook_registry.hpp"
#include "core/util/snapshot_map.hpp"
#include "core/util/log.hpp"

#include <windows.h>
#include <algorithm>
#include <cmath>
#include <string_view>
#include <unordered_set>
#include <vector>

using unity::Vector2;
using unity::Vector3;

namespace Layout::Adv {
namespace {

// ==================== Constants & Types ====================
constexpr bool kLog = true;
constexpr float kVerticalBaselineAspect = 0.75f;
// VerticalMax (0.75) / VerticalMin (1 / 2.35): portrait BackgroundPositionCorrection constant.
constexpr float kPortraitBgPosCorrection = 0.75f * 2.35f;
using GetScaleFn_t = void (*)(void* self, Vector3* out, const MethodInfo* method);
using RawImageGetTexFn_t = void* (*)(void* self, const MethodInfo* method);
using GetEngineFn_t = void* (*)(void* self, const MethodInfo* method);
using GetActiveFn_t = bool (*)(void* self, const MethodInfo* method);
using GetEnabledFn_t = bool (*)(void* self, const MethodInfo* method);
using SetEnabledFn_t = void (*)(void* self, bool value, const MethodInfo* method);
using GetComponentsFn_t = void* (*)(void* self, void* typeObj, const MethodInfo* method);

// ==================== IL2CPP Metadata Reflection ====================
il2cpp::AutoClass _clsRawImage{"RawImage", "UnityEngine.UI", "UnityEngine.UI"};
il2cpp::AutoClass _clsMask{"Mask", "UnityEngine.UI", "UnityEngine.UI"};
il2cpp::AutoClass _clsUIManager{"UIManager", "Campus.ADV", "ADV.Runtime"};
il2cpp::AutoClass _clsAbstractMgr{"AbstractManager", "Uguiss", "Uguiss.Runtime"};
il2cpp::AutoClass _clsAdvEngine{"ADVEngine", "Campus.ADV", "ADV.Runtime"};
il2cpp::AutoClass _clsEnvMgr{"EnvironmentManager", "Campus.ADV", "ADV.Runtime"};
il2cpp::AutoClass _clsBgData{"BackgroundData", "Campus.ADV", "ADV.Runtime", "EnvironmentManager"};
il2cpp::AutoClass _clsSceneLoader{"AssetBundleSceneLoader", "Campus.Common", "campus-submodule.Runtime"};
il2cpp::AutoClass _clsIrisShotView{"IrisShotView", "Campus.ADV", "ADV.Runtime"};

il2cpp::AutoMethod<RawImageGetTexFn_t> _fnRawImageGetTex{&_clsRawImage, "get_texture"};
il2cpp::AutoMethod<GetScaleFn_t> _fnGetScale{
    &unity::classes::Transform, "get_localScale_Injected", {"System.IntPtr", "UnityEngine.Vector3&"}
};
il2cpp::AutoMethod<GetEngineFn_t> _fnGetEngine{&_clsAbstractMgr, "get_Engine", 0};
il2cpp::AutoMethod<GetActiveFn_t> _fnGetActiveInHierarchy{&unity::classes::GameObject, "get_activeInHierarchy", 0};
il2cpp::AutoMethod<GetEnabledFn_t> _fnBehaviourGetEnabled{&unity::classes::Behaviour, "get_enabled", 0};
il2cpp::AutoMethod<SetEnabledFn_t> _fnBehaviourSetEnabled{
    &unity::classes::Behaviour, "set_enabled", {"System.Boolean"}
};
il2cpp::AutoMethod<GetComponentsFn_t> _fnGetComponents{&unity::classes::GameObject, "GetComponents", {"System.Type"}};

il2cpp::AutoField _offEngineType{&_clsAdvEngine, "_engineType"};
il2cpp::AutoField _offMainLayer{&_clsUIManager, "_mainLayer"};
il2cpp::AutoField _offUILayer{&_clsUIManager, "_uiLayer"};
il2cpp::AutoField _offRoot{&_clsUIManager, "_root"};
il2cpp::AutoField _offContentRoot{&_clsUIManager, "_contentRoot"};
il2cpp::AutoField _offPlayerControlRoot{&_clsUIManager, "_playerControlRoot"};
il2cpp::AutoField _offPlayerControlView{&_clsUIManager, "_playerControlView"};
il2cpp::AutoField _offMain{&_clsUIManager, "_mainCover"};
il2cpp::AutoField _offContent{&_clsUIManager, "_contentCover"};
il2cpp::AutoField _offMessage{&_clsUIManager, "_messageCover"};
il2cpp::AutoField _offUI{&_clsUIManager, "_uiCover"};
il2cpp::AutoField _offIris{&_clsUIManager, "_contentIrisShotView"};
il2cpp::AutoField _offUIBlocking{&_clsUIManager, "_uiBlocking"};
il2cpp::AutoField _offBgPosCorrection{&_clsUIManager, "<BackgroundPositionCorrection>k__BackingField"};
il2cpp::AutoField _offIrisMaskTarget{&_clsIrisShotView, "_maskTarget"};
il2cpp::AutoField _offEnvCurrentBg{&_clsEnvMgr, "_currentBackground"};
il2cpp::AutoField _offBgLoader{&_clsBgData, "_loader"};
il2cpp::AutoField _offBgPrefab{&_clsBgData, "_prefab"};
il2cpp::AutoField _offBgRoot{&_clsBgData, "_root"};
il2cpp::AutoField _offBgImageContainer{&_clsBgData, "_imageContainer"};
il2cpp::AutoField _offLoaderSceneName{&_clsSceneLoader, "<SceneName>k__BackingField"};

// ==================== Internal State ====================
SnapshotMap<Vector3> origRTScale;
SnapshotMap<Vector3> origCoverScale;
SnapshotMap<bool> origBehaviourEnabled;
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

void UIManager_OnUpdateAspect_Hook(
    void* self, Vector2 screenSize, Vector2 aspectRatio, bool isHorizontal, const MethodInfo* method
);
decltype(&UIManager_OnUpdateAspect_Hook) UIManager_OnUpdateAspect_Orig = nullptr;

void IrisShotView_SetProgress_Hook(void* self, float progress, const MethodInfo* method);
decltype(&IrisShotView_SetProgress_Hook) IrisShotView_SetProgress_Orig = nullptr;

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
AutoHookMethod _regUIManagerOnUpdateAspect{
    &_clsUIManager,
    "OnUpdateAspect",
    {"UnityEngine.Vector2", "UnityEngine.Vector2", "System.Boolean"},
    UIManager_OnUpdateAspect_Hook,
    &UIManager_OnUpdateAspect_Orig
};
AutoHookMethod _regIrisShotViewSetProgress{
    &_clsIrisShotView, "SetProgress", {"System.Single"}, IrisShotView_SetProgress_Hook, &IrisShotView_SetProgress_Orig
};

// ==================== Implementation & Slices ====================

// -------------------- Scale Helpers --------------------

bool SetScale(void* component, float scaleX, float scaleY, float scaleZ) {
    void* nativeTransform = unity::GetNativePtr(unity::GetComponentTransform(component));
    if (!nativeTransform) return false;
    Vector3 scaleVec{scaleX, scaleY, scaleZ};
    unity::SetLocalScale(nativeTransform, &scaleVec);
    return true;
}

Vector3 GetScale(void* component) {
    Vector3 result{1.0f, 1.0f, 1.0f};
    void* nativeTransform = unity::GetNativePtr(unity::GetComponentTransform(component));
    if (nativeTransform) _fnGetScale(nativeTransform, &result, nullptr);
    return result;
}

// Scene transitions may destroy a cached UI object before its owning ADV ends.
// Keep a bad entry from preventing the remaining scales from being restored.
bool RestoreScaleSafely(void* component, const Vector3& scale, const wchar_t* label) {
    bool restored = false;
    __try {
        restored = SetScale(component, scale.x, scale.y, scale.z);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        log_write<kLog>(L"[adv] Restore skipped: {}={:p} access violation\n", label, component);
        return false;
    }
    if (!restored) log_write<kLog>(L"[adv] Restore skipped: {}={:p} has no native Transform\n", label, component);
    return restored;
}

bool RestoreEnabledSafely(void* behaviour, bool enabled, const wchar_t* label) {
    bool restored = false;
    __try {
        if (unity::GetNativePtr(behaviour)) {
            _fnBehaviourSetEnabled(behaviour, enabled, nullptr);
            restored = true;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        log_write<kLog>(L"[adv] Restore skipped: {}={:p} access violation\n", label, behaviour);
        return false;
    }
    return restored;
}

// -------------------- UIManager Lookup Helpers --------------------

bool IsUIManagerActive(void* uiManager) {
    void* go = unity::GetGameObject(uiManager);
    return go && _fnGetActiveInHierarchy(go, nullptr);
}

int ReadEngineType(void* uiManager) {
    void* engine = _fnGetEngine(uiManager, nullptr);
    if (!engine || !unity::IsInstanceOf(engine, &_clsAdvEngine)) return -1;
    return _offEngineType.Read<int32_t>(engine);
}

// Collect vertical ADV UIManagers; prefer active instances, falling back to inactive
// loading instances when none is active yet so pre-activation loading still stretches.
// ADVEngineType: Horizontal = 0, Vertical = 1.
std::vector<void*> CollectVerticalUIManagers() {
    auto all = unity::FindAllObjects(&_clsUIManager, true);
    if (all.empty()) {
        all = unity::FindAllObjects(&_clsUIManager, false);
    }
    if (all.empty()) {
        if (void* first = unity::FindFirstObject(&_clsUIManager)) {
            all.push_back(first);
        }
    }
    std::vector<void*> vertical;
    std::vector<void*> activeVertical;
    for (void* uim : all) {
        if (!uim) continue;
        const int engineType = ReadEngineType(uim);
        const bool active = IsUIManagerActive(uim);
        if (engineType == 0) continue; // Skip HorizontalADVEngine (Horizontal = 0)
        vertical.push_back(uim);
        if (active) activeVertical.push_back(uim);
    }
    if (vertical.empty()) {
        log_write<kLog>(L"[adv] CollectVerticalUIManagers: all={} vertical=0\n", all.size());
    }
    return activeVertical.empty() ? vertical : activeVertical;
}

// -------------------- Hierarchy & Target Collection Helpers --------------------

void* FindChild(void* parentTransform, std::wstring_view name) {
    if (!parentTransform) return nullptr;
    const int childCount = unity::GetChildCount(parentTransform);
    for (int i = 0; i < childCount; i++) {
        void* child = unity::GetChild(parentTransform, i);
        if (child && unity::GetName(child) == name) return child;
    }
    return nullptr;
}

std::vector<void*> CollectMainLayerTargets(void* uiManager) {
    std::vector<void*> targets;
    void* mainLayerTransform = unity::GetComponentTransform(_offMainLayer.Ref(uiManager));
    if (!mainLayerTransform) return targets;

    constexpr std::wstring_view kNames[] = {L"Render Target", L"Capture Target"};
    for (auto name : kNames) {
        if (void* child = FindChild(mainLayerTransform, name)) {
            targets.push_back(child);
        }
    }
    return targets;
}

// Collect full-width overlays/hitboxes locked inside 3:4 ADV roots.
// Note: IrisShotView scales only its backing Mask (not the root/MaskTargetContainer) so the
// circular MaskTarget keeps its 1:1 aspect ratio and unskewed focus coordinates.
std::vector<void*> CollectWidescreenOverlays(void* uiManager) {
    std::vector<void*> targets;
    il2cpp::AutoField* directFields[] = {&_offMain, &_offContent, &_offMessage, &_offUI, &_offUIBlocking};
    for (auto* off : directFields) {
        if (void* comp = off->Ref(uiManager)) targets.push_back(comp);
    }

    if (void* irisTransform = unity::GetComponentTransform(_offIris.Ref(uiManager))) {
        if (void* mask = FindChild(irisTransform, L"Mask")) targets.push_back(mask);
    }
    if (void* uiLayerTransform = unity::GetComponentTransform(_offUILayer.Ref(uiManager))) {
        if (void* touchScreen = FindChild(uiLayerTransform, L"Touch Screen")) targets.push_back(touchScreen);
    }
    if (void* pcvTransform = unity::GetComponentTransform(_offPlayerControlView.Ref(uiManager))) {
        if (void* group = FindChild(pcvTransform, L"Group")) {
            if (void* bg = FindChild(group, L"Background")) {
                void* img = FindChild(bg, L"Image");
                targets.push_back(img ? img : bg);
            }
        }
    }
    return targets;
}

void StretchTargets(
    const std::vector<void*>& targets, float physAspect, SnapshotMap<Vector3>& snapshot, void* uiManager,
    const wchar_t* tag
) {
    const float targetScale = physAspect / kVerticalBaselineAspect;
    for (void* target : targets) {
        Vector3 curScale = GetScale(target);
        if (std::abs(curScale.x - targetScale) < 0.001f) continue;

        snapshot.SaveIfMissing(target, curScale);
        if (tag) {
            log_write<kLog && kVerboseLog>(
                L"[adv] Stretch {} '{}' ({:.4f},{:.4f},{:.4f})→({:.4f},1,1) uim={:p}\n", tag, unity::GetName(target),
                curScale.x, curScale.y, curScale.z, targetScale, uiManager
            );
        }
        SetScale(target, targetScale, 1.0f, 1.0f);
    }
}

void ResetUntrackedTargets(const std::vector<void*>& targets) {
    for (void* target : targets) {
        if (target && GetScale(target).x > 1.01f) {
            SetScale(target, 1.0f, 1.0f, 1.0f);
        }
    }
}

// -------------------- Container Mask Bypass --------------------

// Vertical ADV prefabs place a 3:4 Mask + backing RawImage on Content Root, Root,
// and Player Control Root, stencil-clipping stretched widescreen targets and covers.
// Disabling the companion RawImage alongside Mask prevents it from drawing an opaque quad.
void DisableContainerMasks(const std::vector<void*>& uiManagers) {
    void* compType = il2cpp::GetTypeObject(unity::classes::Component.klass);
    if (!compType) return;

    il2cpp::AutoField* containers[] = {&_offContentRoot, &_offRoot, &_offPlayerControlRoot};
    for (void* uiManager : uiManagers) {
        for (auto* off : containers) {
            void* container = off->Ref(uiManager);
            void* go = container ? unity::GetGameObject(container) : nullptr;
            if (!go) continue;

            void* arr = _fnGetComponents(go, compType, nullptr);
            void* maskComp = nullptr;
            void* rawImgComp = nullptr;
            for (void* component : il2cpp::GetArraySpan<void*>(arr)) {
                if (!component) continue;
                if (!maskComp && unity::IsInstanceOf(component, &_clsMask))
                    maskComp = component;
                else if (!rawImgComp && unity::IsInstanceOf(component, &_clsRawImage))
                    rawImgComp = component;
            }
            if (!maskComp || !_fnBehaviourGetEnabled(maskComp, nullptr)) continue;

            origBehaviourEnabled.SaveIfMissing(maskComp, true);
            _fnBehaviourSetEnabled(maskComp, false, nullptr);

            bool rawDisabled = false;
            if (rawImgComp && _fnBehaviourGetEnabled(rawImgComp, nullptr)) {
                origBehaviourEnabled.SaveIfMissing(rawImgComp, true);
                _fnBehaviourSetEnabled(rawImgComp, false, nullptr);
                rawDisabled = true;
            }
            log_write<kLog && kVerboseLog>(
                L"[adv] Disabled 3:4 Mask on '{}' uim={:p} rawDisabled={}\n", unity::GetName(go), uiManager, rawDisabled
            );
        }
    }
}

// -------------------- 2D Scene Cache & Runtime Sync --------------------

bool IsBackgroundData2D(void* bgData) {
    if (!bgData) return false;
    if (unity::GetNativePtr(_offBgImageContainer.Ref(bgData))) {
        return true;
    }
    if (void* prefab = _offBgPrefab.Ref(bgData); unity::GetNativePtr(prefab)) {
        if (unity::GetName(prefab).starts_with(L"env_2d_adv")) return true;
    }
    if (void* root = _offBgRoot.Ref(bgData); unity::GetNativePtr(root)) {
        if (unity::GetName(root).starts_with(L"env_2d_adv")) return true;
    }
    if (void* loader = _offBgLoader.Ref(bgData); unity::GetNativePtr(loader)) {
        if (void* sceneName = _offLoaderSceneName.Ref(loader)) {
            if (il2cpp::ManagedStringView(sceneName).starts_with(L"env_2d_adv")) return true;
        }
    }
    return false;
}

bool ScanFor2DScene() {
    bool foundActiveVerticalEnv = false;
    for (void* envMgr : unity::FindAllObjects(&_clsEnvMgr)) {
        if (!envMgr || ReadEngineType(envMgr) != 1 || !IsUIManagerActive(envMgr)) continue;
        foundActiveVerticalEnv = true;
        if (clearedEnvs.contains(envMgr)) continue;
        if (IsBackgroundData2D(_offEnvCurrentBg.Ref(envMgr))) return true;
    }
    if (foundActiveVerticalEnv) return false;

    auto rawImages = unity::FindAllObjects(&_clsRawImage);
    for (void* rawImage : rawImages) {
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

    const bool next = Is2DScene();
    if (next != prev) {
        log_write<kLog>(L"[adv] 2D scene changed mid-ADV: {} -> {}\n", prev, next);
        Scene2DChanged.publish();
    }
}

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

// Campus.ADV.UIManager.OnUpdateAspect
void UIManager_OnUpdateAspect_Hook(
    void* self, Vector2 screenSize, Vector2 aspectRatio, bool isHorizontal, const MethodInfo* method
) {
    UIManager_OnUpdateAspect_Orig(self, screenSize, aspectRatio, isHorizontal, method);

    // Game computes min(screenH / screenW, 0.75) / (1 / 2.35), which drops below 1.7625 in
    // landscape even though Background Canvas still uses 1080x1920 Expand (height 1920).
    if (screenSize.x > screenSize.y && ReadEngineType(self) == 1 && !LifecycleState::IsHorizontalVideoActive()) {
        if (_offBgPosCorrection.Read<float>(self) < kPortraitBgPosCorrection - 0.001f) {
            _offBgPosCorrection.Write<float>(self, kPortraitBgPosCorrection);
        }
    }
}

// Campus.ADV.IrisShotView.SetProgress
void IrisShotView_SetProgress_Hook(void* self, float progress, const MethodInfo* method) {
    IrisShotView_SetProgress_Orig(self, progress, method);
    if (!Render::ShouldStretchVerticalAdv() || progress <= 0.0f || progress >= 1.0f) return;

    const float physAspect = State::GetPhysAspect();
    if (physAspect <= kVerticalBaselineAspect) return;

    void* maskTarget = _offIrisMaskTarget.Ref(self);
    if (!maskTarget) return;

    // Prefab BaseScale (1.25) matches the 3:4 circumcircle (sqrt(0.75^2 + 1^2)). Boost
    // smoothly toward the widescreen circumcircle as progress -> 1 so corners do not pop.
    const float diagFactor = std::sqrt(physAspect * physAspect + 1.0f) / 1.25f;
    if (diagFactor <= 1.0f) return;

    const float factor = 1.0f + (diagFactor - 1.0f) * (progress * progress);
    const float scale = 1.25f * progress * factor;
    SetScale(maskTarget, scale, scale, scale);
}

AutoInit _subAdv2DCache{[] {
    // Priority 20 runs before Render::Coordinator (10) so scene entry never reads stale 2D state.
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

bool Is2DScene() {
    if (is2DSceneDirty) {
        cached2DScene = ScanFor2DScene();
        is2DSceneDirty = false;
    }
    return cached2DScene;
}

void Invalidate2DSceneCache() {
    is2DSceneDirty = true;
}

void Refresh2DSceneState() {
    OnBackgroundChanged();
}

void Apply() {
    const float physAspect = State::GetPhysAspect();

    if (physAspect <= kVerticalBaselineAspect) return;
    if (!LifecycleState::IsAdvActive() || LifecycleState::IsLiveActive()) return;
    if (!Config::AdvExpand) return;
    if (!Config::Adv2DExpand && Is2DScene()) {
        Restore(true);
        return;
    }
    if (LifecycleState::IsHorizontalAdvActive() || LifecycleState::IsHorizontalVideoActive()) {
        Restore(true);
        return;
    }

    auto uiManagers = CollectVerticalUIManagers();
    if (uiManagers.empty()) return;

    log_write<kLog && kVerboseLog>(
        L"[adv] Apply stretch layout (physAspect={:.4f} session={})\n", physAspect, LifecycleState::GetAdvSession()
    );
    for (void* uiManager : uiManagers) {
        StretchTargets(CollectMainLayerTargets(uiManager), physAspect, origRTScale, uiManager, L"MainLayer");
        StretchTargets(CollectWidescreenOverlays(uiManager), physAspect, origCoverScale, uiManager, nullptr);
    }
    DisableContainerMasks(uiManagers);
}

void Restore(bool clearState) {
    origBehaviourEnabled.Restore(
        [](void* comp, bool enabled) -> bool { return RestoreEnabledSafely(comp, enabled, L"Mask/RawImage"); },
        clearState
    );

    origRTScale.Restore(
        [](void* comp, const Vector3& scale) -> bool { return RestoreScaleSafely(comp, scale, L"MainLayer"); },
        clearState
    );

    origCoverScale.Restore(
        [](void* comp, const Vector3& scale) -> bool { return RestoreScaleSafely(comp, scale, L"Overlay"); }, clearState
    );

    // Reset untracked objects if still stretched.
    for (void* uiManager : unity::FindAllObjects(&_clsUIManager, true)) {
        if (!uiManager) continue;
        ResetUntrackedTargets(CollectMainLayerTargets(uiManager));
        ResetUntrackedTargets(CollectWidescreenOverlays(uiManager));
    }
}

} // namespace Layout::Adv
