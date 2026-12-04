/**
 * @file adv_transition.cpp
 * @brief ADV transition prefab-layer scaling and 3D dark backdrop prop adaptation.
 *
 * Key Mechanisms:
 * - Vertical-Only Gate: Restricts 0.75-baseline scaling to vertical ADV scenes via
 *   `Render::ShouldStretchVerticalAdv()`, leaving native horizontal ADV untouched.
 * - Prefab-Layered Transition Scaling: Hooks `TransitionData.SetActive` (since `TransitionData.Seek`
 *   and `SetActive` inline `TransitionPlayerData` calls) and scales only outer fill layers:
 *   blinds (`Images` X-only, preserving Y and `idleImages`) and clocks (`MaskImage` uniform +
 *   `CoverOutLine`/`SideImages` X-only, keeping `TransitionTimeClock` at 1:1).
 * - Resource-Tracked Dark Props: Tracks `mdl_env_cmn-parts_city-black-00` instances at `AddProp`,
 *   reads incoming `TransformData.scale` read-only (never mutating shared clip or `DefaultTransform`
 *   data), and multiplies both local X and Z by `scaleFactor` on `_transform` to cover arbitrary Y rotations.
 * - Live Hot-Switching: Refreshes active transitions and tracked dark props on `AdvExpandChanged`,
 *   `OrientChanged`, and `ConfigChanged`.
 */

#include "core/hook_engine.hpp"
#include "core/hook_registry.hpp"
#include "core/util/log.hpp"
#include "il2cpp/types.hpp"
#include "il2cpp/unity/object.hpp"
#include "il2cpp/unity/transform.hpp"
#include "landscape/anim/anim_utils.hpp"
#include "landscape/layout/adv.hpp"
#include "render/coordinator.hpp"
#include "state/lifecycle_state.hpp"
#include "state/state_core.hpp"

#include <algorithm>
#include <string_view>
#include <unordered_map>
#include <vector>

using unity::Vector3;

namespace {

// ==================== Constants & Types ====================
constexpr bool kLog = true;

struct DarkPropState {
    Vector3 nativeScale{1.0f, 1.0f, 1.0f};
    bool hasLayout = false;
};

using GetActiveSelfFn_t = bool (*)(void* gameObject, const MethodInfo* method);
using PropMgrGetPropFn_t = void* (*)(void* propMgr, il2cpp::String* id, const MethodInfo* method);

// ==================== IL2CPP Metadata Reflection ====================
il2cpp::AutoClass _clsTransitionMgr{"TransitionManager", "Campus.ADV", "ADV.Runtime"};
il2cpp::AutoClass _clsTransitionData{"TransitionData", "Campus.ADV", "ADV.Runtime"};
il2cpp::AutoClass _clsTransitionPlayerData{"TransitionPlayerData", "Campus.ADV", "ADV.Runtime"};
il2cpp::AutoClass _clsTransformData{"TransformData", "Campus.ADV", "ADV.Runtime"};
il2cpp::AutoClass _clsPropMgr{"PropManager", "Campus.ADV", "ADV.Runtime"};
il2cpp::AutoClass _clsProp{"Prop", "Campus.ADV", "ADV.Runtime", "PropManager"};

il2cpp::AutoField _offTransPlayerData{&_clsTransitionData, "playerData"};
il2cpp::AutoField _offTransGo{&_clsTransitionPlayerData, "gameObject"};
il2cpp::AutoField _offTransformScale{&_clsTransformData, "scale"};
il2cpp::AutoField _offPropTransform{&_clsProp, "_transform"};

il2cpp::AutoMethod<GetActiveSelfFn_t> _fnGetActiveSelf{&unity::classes::GameObject, "get_activeSelf", 0};
il2cpp::AutoMethod<PropMgrGetPropFn_t> _fnPropMgrGetProp{&_clsPropMgr, "GetProp", {"System.String"}};

// ==================== Internal State ====================
std::vector<void*> trackedTransitionPlayers;
std::unordered_map<void*, DarkPropState> trackedDarkProps;

// ==================== Hook Declarations & Orig ====================
void* TransitionMgr_GetTransition_Hook(
    void* self, void* assetFile, int type, void* characterData, const MethodInfo* method
);
decltype(&TransitionMgr_GetTransition_Hook) TransitionMgr_GetTransition_Orig = nullptr;

void TransitionMgr_OnClear_Hook(void* self, const MethodInfo* method);
decltype(&TransitionMgr_OnClear_Hook) TransitionMgr_OnClear_Orig = nullptr;

void TransitionData_SetActive_Hook(void* self, bool value, const MethodInfo* method);
decltype(&TransitionData_SetActive_Hook) TransitionData_SetActive_Orig = nullptr;

void PropMgr_AddProp_Hook(
    void* self, il2cpp::String* id, void* prefab, il2cpp::String* heightTargetId, const MethodInfo* method
);
decltype(&PropMgr_AddProp_Hook) PropMgr_AddProp_Orig = nullptr;

void PropMgr_ResetProps_Hook(void* self, const MethodInfo* method);
decltype(&PropMgr_ResetProps_Hook) PropMgr_ResetProps_Orig = nullptr;

void Prop_SetLayout_TD_Hook(void* self, void* data, const MethodInfo* method);
decltype(&Prop_SetLayout_TD_Hook) Prop_SetLayout_TD_Orig = nullptr;

// ==================== Auto Registration ====================
AutoHookMethod _regTransitionMgrGet{
    &_clsTransitionMgr, "GetTransition", 3, TransitionMgr_GetTransition_Hook, &TransitionMgr_GetTransition_Orig
};
AutoHookMethod _regTransitionMgrClear{
    &_clsTransitionMgr, "OnClear", 0, TransitionMgr_OnClear_Hook, &TransitionMgr_OnClear_Orig
};
AutoHookMethod _regTransitionDataSetActive{
    &_clsTransitionData, "SetActive", {"System.Boolean"}, TransitionData_SetActive_Hook, &TransitionData_SetActive_Orig
};
AutoHookMethod _regPropMgrAddProp{&_clsPropMgr, "AddProp", 3, PropMgr_AddProp_Hook, &PropMgr_AddProp_Orig};
AutoHookMethod _regPropMgrResetProps{&_clsPropMgr, "ResetProps", 0, PropMgr_ResetProps_Hook, &PropMgr_ResetProps_Orig};
AutoHookMethod _regPropSetLayout{
    &_clsProp, "SetLayout", {"Campus.ADV.TransformData"}, Prop_SetLayout_TD_Hook, &Prop_SetLayout_TD_Orig
};

// ==================== Implementation & Slices ====================

// -------------------- Shared Scale Helpers --------------------

float ComputeExpandScale() {
    if (!Render::ShouldStretchVerticalAdv()) return 1.0f;
    return std::max(State::GetPhysAspect() / LandscapeAnim::kPortraitContentAspect, 1.0f);
}

// -------------------- Layered Transition Adaptation --------------------

void TrackTransitionPlayer(void* playerData) {
    if (!playerData) return;
    if (std::ranges::find(trackedTransitionPlayers, playerData) == trackedTransitionPlayers.end()) {
        trackedTransitionPlayers.push_back(playerData);
    }
}

void ApplyTransitionLayout(void* playerData, float scaleFactor) {
    void* gameObject = _offTransGo.Ref(playerData);
    void* rootTransform = unity::GetGameObjectTransform(gameObject);
    if (!rootTransform) return;

    // Blinds transitions (change_p / event_change / change_l): stretch only Images along X,
    // keeping root and center idleImages untouched and Y at 1.0 so top/bottom strips stay in view.
    if (void* images = unity::FindChild(rootTransform, L"Images");
        images && (unity::FindChild(rootTransform, L"idleImages") || unity::FindChild(rootTransform, L"IdleImages"))) {
        LandscapeAnim::SetScaleIfChanged(images, Vector3{scaleFactor, 1.0f, 1.0f}, L"ADV/Transition/Images");
        return;
    }

    // Clock transitions (time_p / event_time): keep TransitionTimeClock at 1:1 while expanding
    // peripheral mask/outline/side layers.
    if (void* rootNode = unity::FindChild(rootTransform, L"Root");
        rootNode && unity::FindChild(rootNode, L"TransitionTimeClock")) {
        LandscapeAnim::SetScaleIfChanged(
            unity::FindChild(rootNode, L"MaskImage"), Vector3{scaleFactor, scaleFactor, 1.0f},
            L"ADV/Transition/MaskImage"
        );
        LandscapeAnim::SetScaleIfChanged(
            unity::FindChild(rootNode, L"CoverOutLine"), Vector3{scaleFactor, 1.0f, 1.0f},
            L"ADV/Transition/CoverOutLine"
        );
        LandscapeAnim::SetScaleIfChanged(
            unity::FindChild(rootNode, L"SideImages"), Vector3{scaleFactor, 1.0f, 1.0f}, L"ADV/Transition/SideImages"
        );
    }
}

// Campus.ADV.TransitionManager.GetTransition
void* TransitionMgr_GetTransition_Hook(
    void* self, void* assetFile, int type, void* characterData, const MethodInfo* method
) {
    void* transitionData = TransitionMgr_GetTransition_Orig(self, assetFile, type, characterData, method);
    TrackTransitionPlayer(_offTransPlayerData.Ref(transitionData));
    return transitionData;
}

// Campus.ADV.TransitionManager.OnClear
void TransitionMgr_OnClear_Hook(void* self, const MethodInfo* method) {
    trackedTransitionPlayers.clear();
    TransitionMgr_OnClear_Orig(self, method);
}

// Campus.ADV.TransitionData.SetActive
void TransitionData_SetActive_Hook(void* self, bool value, const MethodInfo* method) {
    TransitionData_SetActive_Orig(self, value, method);
    if (!value) return;

    void* playerData = _offTransPlayerData.Ref(self);
    if (!playerData) return;
    TrackTransitionPlayer(playerData);
    ApplyTransitionLayout(playerData, ComputeExpandScale());
}

// -------------------- Resource-Tracked Dark Prop Adaptation --------------------

bool IsDarkBackdropPrefab(void* prefab, il2cpp::String* id) {
    if (unity::GetName(prefab).contains(L"mdl_env_cmn-parts_city-black-00")) return true;
    const auto idView = il2cpp::ManagedStringView(id);
    return idView == L"kokoro" || idView == L"black" || idView == L"black_variant";
}

void ApplyDarkPropScale(void* prop, const Vector3& nativeScale, float scaleFactor) {
    void* transform = _offPropTransform.Ref(prop);
    const Vector3 targetScale{nativeScale.x * scaleFactor, nativeScale.y, nativeScale.z * scaleFactor};
    LandscapeAnim::SetScaleIfChanged(transform, targetScale, L"ADV/DarkProp");
}

// Campus.ADV.PropManager.AddProp
void PropMgr_AddProp_Hook(
    void* self, il2cpp::String* id, void* prefab, il2cpp::String* heightTargetId, const MethodInfo* method
) {
    const bool track = IsDarkBackdropPrefab(prefab, id);
    PropMgr_AddProp_Orig(self, id, prefab, heightTargetId, method);
    if (!track) return;

    if (void* prop = _fnPropMgrGetProp(self, id, nullptr)) {
        trackedDarkProps.try_emplace(prop, DarkPropState{});
        log_write<kLog && kVerboseLog>(
            L"[adv] Tracked dark prop '{}' (prefab='{}') prop={:p}\n", il2cpp::ManagedStringView(id),
            unity::GetName(prefab), prop
        );
    }
}

// Campus.ADV.PropManager.ResetProps
void PropMgr_ResetProps_Hook(void* self, const MethodInfo* method) {
    trackedDarkProps.clear();
    PropMgr_ResetProps_Orig(self, method);
}

// Campus.ADV.Prop.SetLayout(TransformData)
void Prop_SetLayout_TD_Hook(void* self, void* data, const MethodInfo* method) {
    Prop_SetLayout_TD_Orig(self, data, method);

    auto it = trackedDarkProps.find(self);
    if (it == trackedDarkProps.end() || !data) return;

    // Read incoming TransformData.scale read-only so shared clip/DefaultTransform assets stay intact.
    const Vector3 nativeScale = _offTransformScale.Read<Vector3>(data);
    it->second.nativeScale = nativeScale;
    it->second.hasLayout = true;
    ApplyDarkPropScale(self, nativeScale, ComputeExpandScale());
}

// -------------------- Lifecycle & Hot-Switch Sync --------------------

void RefreshActiveTransitionsAndProps() {
    if (!LifecycleState::IsAdvActive() || LifecycleState::IsLiveActive()) return;

    const float scaleFactor = ComputeExpandScale();

    std::erase_if(trackedTransitionPlayers, [scaleFactor](void* playerData) {
        void* gameObject = _offTransGo.Ref(playerData);
        if (!unity::GetNativePtr(gameObject)) return true;
        if (_fnGetActiveSelf(gameObject, nullptr)) {
            ApplyTransitionLayout(playerData, scaleFactor);
        }
        return false;
    });

    std::erase_if(trackedDarkProps, [scaleFactor](const auto& entry) {
        const auto& [prop, state] = entry;
        void* transform = _offPropTransform.Ref(prop);
        if (!unity::GetNativePtr(transform)) return true;
        if (state.hasLayout) {
            ApplyDarkPropScale(prop, state.nativeScale, scaleFactor);
        }
        return false;
    });
}

AutoInit _subAdvTransitionLifecycle{[] {
    LifecycleState::SceneChanged.subscribe([](bool, bool isAdv) {
        if (!isAdv) {
            trackedTransitionPlayers.clear();
            trackedDarkProps.clear();
        } else {
            RefreshActiveTransitionsAndProps();
        }
    });
    Layout::Adv::Scene2DChanged.subscribe([] { RefreshActiveTransitionsAndProps(); });
    Render::AdvExpandChanged.subscribe([](bool) { RefreshActiveTransitionsAndProps(); });
    State::OrientChanged.subscribe([](State::Orient, State::Orient) { RefreshActiveTransitionsAndProps(); });
    HookEngine::ConfigChanged.subscribe([] { RefreshActiveTransitionsAndProps(); });
}};

} // namespace
