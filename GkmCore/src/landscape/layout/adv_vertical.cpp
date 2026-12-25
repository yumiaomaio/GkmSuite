/**
 * @file adv_vertical.cpp
 * @brief Vertical ADV UI widescreen adaptation, transition cover stretching, and 3:4 mask bypass.
 *
 * Key Mechanisms:
 * - 4:3 Baseline Projection: Vanilla vertical ADV assumes a 4:3 (0.75 aspect) canvas. In
 *   widescreen, stretches Render Target and fade covers (_mainCover, _contentCover,
 *   _messageCover, _uiCover, _contentIrisShotView) by (physAspect / 0.75) to fill the screen.
 * - 3:4 Container Mask Bypass: Prefabs place a stencil Mask + opaque white
 *   backing RawImage (m_ShowMaskGraphic=false) on _contentRoot, _root, and _playerControlRoot.
 *   Both Mask and its companion RawImage are disabled together while ADVAspectFitter keeps
 *   dialogue and UI anchors centered.
 * - Active Vertical UIManager Selection: Enumerates active/inactive UIManagers, filters out
 *   Horizontal (0) engines, and prefers active instances over Stop()-deactivated leftovers.
 * - Non-Destructive State Restoration & SEH Defense: Snapshots pre-stretch scales and
 *   Mask/RawImage enabled states in SnapshotMap with SEH guards against destroyed UI nodes.
 */

#include "render/coordinator.hpp"
#include "state/lifecycle_state.hpp"
#include "state/state_core.hpp"
#include "il2cpp/unity/object.hpp"
#include "il2cpp/unity/transform.hpp"
#include "core/hook_registry.hpp"
#include "core/util/log.hpp"
#include "core/util/snapshot_map.hpp"

#include <windows.h>
#include <cmath>
#include <cstdint>
#include <string_view>
#include <vector>

using unity::Vector2;
using unity::Vector3;

namespace {

// ==================== Constants & Types ====================
constexpr bool kLog = true;
constexpr int32_t kVerticalEngineType = 1;
// VerticalMax (0.75) / VerticalMin (1 / 2.35): portrait BackgroundPositionCorrection constant.
constexpr float kPortraitBgPosCorrection = Render::kAdvVertBaselineAspect * Render::kAspect21_9;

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
il2cpp::AutoClass _clsIrisShotView{"IrisShotView", "Campus.ADV", "ADV.Runtime"};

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

// ==================== Internal State ====================
SnapshotMap<Vector3> origRTScale;
SnapshotMap<Vector3> origCoverScale;
SnapshotMap<bool> origBehaviourEnabled;

// ==================== Hook Declarations & Orig ====================
void UIManager_OnUpdateAspect_Hook(
    void* self, Vector2 screenSize, Vector2 aspectRatio, bool isHorizontal, const MethodInfo* method
);
decltype(&UIManager_OnUpdateAspect_Hook) UIManager_OnUpdateAspect_Orig = nullptr;

void IrisShotView_SetProgress_Hook(void* self, float progress, const MethodInfo* method);
decltype(&IrisShotView_SetProgress_Hook) IrisShotView_SetProgress_Orig = nullptr;

// ==================== Auto Registration ====================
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
    return unity::GetLocalScale(unity::GetNativePtr(unity::GetComponentTransform(component)));
}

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

// -------------------- UIManager Lookup & Target Collection --------------------

bool IsComponentActiveInHierarchy(void* component) {
    void* go = unity::GetGameObject(component);
    return go && _fnGetActiveInHierarchy(go, nullptr);
}

int32_t ReadEngineType(void* uiManager) {
    void* engine = _fnGetEngine(uiManager, nullptr);
    if (!unity::IsInstanceOf(engine, &_clsAdvEngine)) return -1;
    return _offEngineType.Read<int32_t>(engine);
}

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
        if (!uim || ReadEngineType(uim) != kVerticalEngineType) continue;
        vertical.push_back(uim);
        if (IsComponentActiveInHierarchy(uim)) activeVertical.push_back(uim);
    }
    if (vertical.empty()) {
        log_write<kLog>(L"[adv] CollectVerticalUIManagers: all={} vertical=0\n", all.size());
    }
    return activeVertical.empty() ? vertical : activeVertical;
}

std::vector<void*> CollectMainLayerTargets(void* uiManager) {
    std::vector<void*> targets;
    void* mainLayerTransform = unity::GetComponentTransform(_offMainLayer.Ref(uiManager));
    if (!mainLayerTransform) return targets;

    constexpr std::wstring_view kNames[] = {L"Render Target", L"Capture Target"};
    for (auto name : kNames) {
        if (void* child = unity::FindChild(mainLayerTransform, name)) {
            targets.push_back(child);
        }
    }
    return targets;
}

// Scale only IrisShotView's backing Mask so circular MaskTarget keeps 1:1 aspect and focus coords.
std::vector<void*> CollectWidescreenOverlays(void* uiManager) {
    std::vector<void*> targets;
    il2cpp::AutoField* directFields[] = {&_offMain, &_offContent, &_offMessage, &_offUI, &_offUIBlocking};
    for (auto* off : directFields) {
        if (void* comp = off->Ref(uiManager)) targets.push_back(comp);
    }

    if (void* mask = unity::FindChild(unity::GetComponentTransform(_offIris.Ref(uiManager)), L"Mask")) {
        targets.push_back(mask);
    }
    if (void* touchScreen = unity::FindChild(unity::GetComponentTransform(_offUILayer.Ref(uiManager)), L"Touch Screen")) {
        targets.push_back(touchScreen);
    }
    if (void* bg = unity::FindDescendant(
            unity::GetComponentTransform(_offPlayerControlView.Ref(uiManager)), {L"Group", L"Background"}
        )) {
        void* img = unity::FindChild(bg, L"Image");
        targets.push_back(img ? img : bg);
    }
    return targets;
}

void StretchTargets(
    const std::vector<void*>& targets, float physAspect, SnapshotMap<Vector3>& snapshot, void* uiManager,
    const wchar_t* tag
) {
    const float targetScale = physAspect / Render::kAdvVertBaselineAspect;
    for (void* target : targets) {
        const Vector3 curScale = GetScale(target);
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

void DisableContainerMasks(const std::vector<void*>& uiManagers) {
    void* compType = il2cpp::GetTypeObject(unity::classes::Component.klass);
    if (!compType) return;

    il2cpp::AutoField* containers[] = {&_offContentRoot, &_offRoot, &_offPlayerControlRoot};
    for (void* uiManager : uiManagers) {
        for (auto* off : containers) {
            void* go = unity::GetGameObject(off->Ref(uiManager));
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

// -------------------- Vertical ADV Hooks --------------------

// Campus.ADV.UIManager.OnUpdateAspect
void UIManager_OnUpdateAspect_Hook(
    void* self, Vector2 screenSize, Vector2 aspectRatio, bool isHorizontal, const MethodInfo* method
) {
    UIManager_OnUpdateAspect_Orig(self, screenSize, aspectRatio, isHorizontal, method);

    // Game computes min(screenH / screenW, 0.75) / (1 / 2.35), which drops below 1.7625 in
    // landscape even though Background Canvas still uses 1080x1920 Expand (height 1920).
    if (screenSize.x > screenSize.y && ReadEngineType(self) == kVerticalEngineType &&
        !LifecycleState::IsHorizontalVideoActive()) {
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
    if (physAspect <= Render::kAdvVertBaselineAspect) return;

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

// -------------------- Layout Apply / Restore & Subscription --------------------

void RestoreLayout(bool clearState) {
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

    for (void* uiManager : unity::FindAllObjects(&_clsUIManager, true)) {
        if (!uiManager || ReadEngineType(uiManager) != kVerticalEngineType) continue;
        ResetUntrackedTargets(CollectMainLayerTargets(uiManager));
        ResetUntrackedTargets(CollectWidescreenOverlays(uiManager));
    }
}

void ApplyLayout() {
    if (LifecycleState::IsHorizontalAdvActive() || LifecycleState::IsHorizontalVideoActive() ||
        !Render::ShouldStretchVerticalAdv()) {
        RestoreLayout(true);
        return;
    }

    auto uiManagers = CollectVerticalUIManagers();
    if (uiManagers.empty()) return;

    const float physAspect = State::GetPhysAspect();
    log_write<kLog && kVerboseLog>(
        L"[adv] Apply stretch layout (physAspect={:.4f} session={})\n", physAspect, LifecycleState::GetAdvSession()
    );
    for (void* uiManager : uiManagers) {
        StretchTargets(CollectMainLayerTargets(uiManager), physAspect, origRTScale, uiManager, L"MainLayer");
        StretchTargets(CollectWidescreenOverlays(uiManager), physAspect, origCoverScale, uiManager, nullptr);
    }
    DisableContainerMasks(uiManagers);
}

AutoInit _subVerticalAdvLayout{[] {
    Render::AdvLayoutSync.subscribe([](Render::AdvSyncAction action) {
        using enum Render::AdvSyncAction;
        switch (action) {
        case Apply:
            ApplyLayout();
            break;
        case RestoreKeepState:
            RestoreLayout(false);
            break;
        case RestoreAndClear:
            RestoreLayout(true);
            break;
        }
    });
}};

} // namespace
