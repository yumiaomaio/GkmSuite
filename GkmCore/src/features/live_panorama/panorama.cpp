/**
 * @file panorama.cpp
 * @brief Synthesizes and manages official Panorama Focus/Crane/Stage/Drone camera rigs in regular Live stages.
 *
 * Key Mechanisms:
 * - Gated LiveType Override: When Config::LivePanoramaEnabled is on (non-tutorial Lives), temporarily sets
 *   LiveFixedData._LiveType = 2 (Panorama), suppresses TutorialType 34, creates missing LiveLoadingParam, and
 *   restores the original _LiveType before any subsequent Live or config-off session.
 * - Full Synthetic Rig Assembly: Disables normal CampusCameraSwitcher, builds 3x Focus (Transposer + Composer
 *   bound to VirtualActor/Head), 2x Crane, 2x Stage, and Drone rigs inside an inactive hierarchy before
 *   activation so SwitchPanoramaCamera.Awake() sees valid references.
 * - Unit Live Actor Identity & Focus Cycling: Resolves actor identities via CampusActorDescriptor, filters
 *   off-stage standby models, cycles Tab / Shift+Tab with GlobalToast feedback, and exposes GetTargetActor().
 * - Stage-Relative Re-Anchoring & Focus Follow: Re-anchors Crane/Stage and Drone slots on >2.5m actor
 *   movement, plus a Ctrl+F-toggleable stabilized actor-facing Focus follow mode (two-stage yaw filter + deadzone).
 * - Local Save Isolation: Suppresses disk writes for LivePanoramaLocalSaveData and evicts LocalSaveManager cache
 *   so regular Live runs never overwrite the user's official Panorama bookmarks.
 */

#include "features/live_panorama/panorama.hpp"
#include "features/live_panorama/internal.hpp"
#include "core/config/main.hpp"
#include "core/hook_engine.hpp"
#include "core/hook_registry.hpp"
#include "core/util/lang.hpp"
#include "core/util/log.hpp"
#include "features/camera/flight_input.hpp"
#include "features/live/metadata.hpp"
#include "il2cpp/api.hpp"
#include "il2cpp/resolve.hpp"
#include "il2cpp/types.hpp"
#include "il2cpp/unity/classes.hpp"
#include "il2cpp/unity/object.hpp"
#include "il2cpp/unity/transform.hpp"
#include "state/lifecycle_state.hpp"
#include "view/dialog/notify_dialog.hpp"
#include "view/toast/toast_overlay.hpp"

#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <vector>

using unity::Vector3;

namespace Live::Panorama {
namespace {

// ==================== Constants & Types ====================
constexpr int32_t kLiveTypePanorama = 2;
constexpr int32_t kPanoramaCameraTypeFocus = 0;
constexpr int32_t kPanoramaCameraTypeCrane = 1;
constexpr int32_t kPanoramaCameraTypeStage = 3;
constexpr int32_t kBindingModeWorldSpace = 4;
constexpr int32_t kHeightCorrectionActorRelativeScale = 1;
constexpr float kFocusFollowY[3] = {-0.15f, -0.10f, -0.20f};
constexpr float kFocusFollowDist[3] = {1.5f, 2.5f, 3.5f};

struct SyntheticActorEntry {
    void* actor = nullptr;
    void* rootTr = nullptr;
    void* headTr = nullptr;
    void* go = nullptr;
    std::wstring name{};
    std::wstring rawId{};
    bool hasDescriptorIdentity = false;
};

struct FocusRig {
    void* sw = nullptr;
    void* vcam = nullptr;
    void* transposer = nullptr;
    void* heightUtil = nullptr;
};

struct DroneSlot {
    bool aligned = false;
    Vector3 idolPos{};
};

struct StageAnchor {
    Vector3 pos{0.0f, 1.35f, 0.0f};
    float floorY = 0.0f;
    float span = 0.0f;
    Vector3 front{0.0f, 0.0f, 1.0f};
    Vector3 right{1.0f, 0.0f, 0.0f};
    bool valid = false;
};

struct PanoramaSession {
    bool forcedPanorama = false;
    void* lastPanoramaManager = nullptr;
    std::vector<SyntheticActorEntry> actors;
    int32_t targetActorIndex = 0;

    void* droneCam = nullptr;
    FocusRig focus[3]{};
    void* craneCams[2]{};
    void* stageCams[2]{};

    int32_t lastSwitchedType = -99;
    int32_t lastDroneIndex = -1;
    DroneSlot droneSlots[4]{};
    Vector3 lastDroneSetPos{};
    Vector3 lastDroneSetIdolPos{};
    bool userCamUpdatedInSwitch = false;

    bool hasCraneAnchor = false;
    bool hasStageAnchor = false;
    Vector3 craneAnchorPos{};
    Vector3 stageAnchorPos{};
    Vector3 lastOpenFront{0.0f, 0.0f, 1.0f};

    bool focusFollowInitialized = false;
    float focusActorYawLPF = 0.0f;
    float focusCamYaw = 0.0f;
    bool suppressedDiskSaveLogged = false;
};

// ==================== IL2CPP Metadata Reflection ====================
il2cpp::AutoClass _clsLiveFixedData{"LiveFixedData", "Campus.Live.Data", "Assembly-CSharp"};
il2cpp::AutoClass _clsLiveSceneModel{"LiveSceneModel", "Campus.Live", "Assembly-CSharp"};
il2cpp::AutoClass _clsLiveModel{"LiveModel", "Campus.Live", "Assembly-CSharp"};
il2cpp::AutoClass _clsLivePanoramaCamModel{"LivePanoramaCameraModel", "Campus.Live", "Assembly-CSharp"};
il2cpp::AutoClass _clsLivePanoramaSaveData{"LivePanoramaLocalSaveData", "Campus.Live", "Assembly-CSharp"};
il2cpp::AutoClass _clsLiveScenePresenter{"LiveScenePresenter", "Campus.Live", "Assembly-CSharp"};
il2cpp::AutoClass _clsLive3DPresenterC{"<>c", "Campus.Live", "Assembly-CSharp", "Live3DPresenter"};

il2cpp::AutoClass _clsVirtualActor{"CampusVirtualActorController", "Campus.Common", "campus-submodule.Runtime"};
il2cpp::AutoClass _clsCampusActorDesc{"CampusActorDescriptor", "Campus.Common", "campus-submodule.Runtime"};
il2cpp::AutoClass _clsTimelineCtrl{"CampusLiveTimelineController", "Campus.Common.Live", "campus-submodule.Runtime"};
il2cpp::AutoClass _clsCameraSwitcher{"CampusCameraSwitcher", "Campus.Common", "campus-submodule.Runtime"};
il2cpp::AutoClass _clsSwitchableCam{"CampusSwitchableCamera", "Campus.Common", "campus-submodule.Runtime"};
il2cpp::AutoClass _clsPanoramaHolder{"PanoramaCameraHolder", "Campus.Common.Panorama", "campus-submodule.Runtime"};
il2cpp::AutoClass _clsHeightCorrectionUtil{
    "SwitchPanoramaCameraHeightCorrectionUtility", "Campus.Common.Panorama", "campus-submodule.Runtime"
};
il2cpp::AutoClass _clsPanoramaCamCtrl{"PanoramaCameraController", "Campus.Common.Panorama", "campus-submodule.Runtime"};
il2cpp::AutoClass _clsCraneCam{"PanoramaCraneActivityController", "Campus.Common.Panorama", "campus-submodule.Runtime"};

il2cpp::AutoClass _clsVcamBase{"CinemachineVirtualCameraBase", "Cinemachine", "Cinemachine"};
il2cpp::AutoClass _clsTransposer{"CinemachineTransposer", "Cinemachine", "Cinemachine"};
il2cpp::AutoClass _clsComposer{"CinemachineComposer", "Cinemachine", "Cinemachine"};
il2cpp::AutoClass _clsRigidbody{"Rigidbody", "UnityEngine", "UnityEngine.PhysicsModule"};
il2cpp::AutoClass _clsSphereCollider{"SphereCollider", "UnityEngine", "UnityEngine.PhysicsModule"};
il2cpp::AutoClass _clsPlayableDirector{"PlayableDirector", "UnityEngine.Playables", "UnityEngine.DirectorModule"};
il2cpp::AutoClass _clsUnityTime{"Time", "UnityEngine", "UnityEngine.CoreModule"};

il2cpp::AutoField _offLiveType{&_clsLiveFixedData, "<LiveType>k__BackingField"};
il2cpp::AutoField _offPlayTutorialType{&_clsLiveSceneModel, "<PlayTutorialType>k__BackingField"};
il2cpp::AutoField _offLiveLoadingParam{&_clsLiveSceneModel, "<LiveLoadingParam>k__BackingField"};
il2cpp::AutoField _offFixedData{&_clsLiveModel, "<FixedData>k__BackingField"};

il2cpp::AutoField _offSceneModel{&_clsLiveScenePresenter, "_sceneModel"};
il2cpp::AutoField _offLiveModel{&_clsLiveScenePresenter, "_liveModel"};

il2cpp::AutoField _offTimelineVirtualActors{&_clsTimelineCtrl, "_virtualActors"};
il2cpp::AutoField _offActorDescUniqueId{&_clsCampusActorDesc, "_uniqueId"};
il2cpp::DynamicField _dynVirtualActorControllerBase{"controllerBase"};
il2cpp::DynamicField _dynActorControllerDescriptor{"_descriptor"};
il2cpp::AutoField _offSwitchableVcam{&_clsSwitchableCam, "virtualCamera"};
il2cpp::AutoField _offSwitchableDirector{&_clsSwitchableCam, "director"};

il2cpp::AutoField _offHolderFocusCameras{&_clsPanoramaHolder, "_focusCameras"};
il2cpp::AutoField _offHolderCraneCameras{&_clsPanoramaHolder, "_craneCameras"};
il2cpp::AutoField _offHolderDroneCamera{&_clsPanoramaHolder, "_droneCamera"};
il2cpp::AutoField _offHolderStageCameras{&_clsPanoramaHolder, "_stageCameras"};

il2cpp::AutoField _offSwitchCameraType{&_clsSwitchPanoramaCam, "_cameraType"};
il2cpp::AutoField _offSwitchHeightUtil{&_clsSwitchPanoramaCam, "_heightCorrectionUtility"};
il2cpp::AutoField _offSwitchEyeOutV{&_clsSwitchPanoramaCam, "_eyeLookOutVirtualAngle"};
il2cpp::AutoField _offSwitchEyeInV{&_clsSwitchPanoramaCam, "_eyeLookAgainVirtualAngle"};
il2cpp::AutoField _offSwitchEyeOutH{&_clsSwitchPanoramaCam, "_eyeLookOutHorizontalAngle"};
il2cpp::AutoField _offSwitchEyeInH{&_clsSwitchPanoramaCam, "_eyeLookAgainHorizontalAngle"};

il2cpp::AutoField _offHcVirtualActor{&_clsHeightCorrectionUtil, "_virtualActorController"};
il2cpp::AutoField _offHcType{&_clsHeightCorrectionUtil, "_heightCorrectionType"};
il2cpp::AutoField _offHcInitPos{&_clsHeightCorrectionUtil, "_initialLocalPosition"};
il2cpp::AutoField _offHcInitAngle{&_clsHeightCorrectionUtil, "_initialLocalAngle"};
il2cpp::AutoField _offHcSaved{&_clsHeightCorrectionUtil, "_isInitialTransformSaved"};

il2cpp::AutoField _offCraneMinY{&_clsCraneCam, "_minY"};
il2cpp::AutoField _offCraneMaxY{&_clsCraneCam, "_maxY"};
il2cpp::AutoField _offCraneSpeed{&_clsCraneCam, "_cameraSpeed"};
il2cpp::AutoField _offCraneMinAX{&_clsCraneCam, "_minAngleXOffset"};
il2cpp::AutoField _offCraneMaxAX{&_clsCraneCam, "_maxAngleXOffset"};
il2cpp::AutoField _offCraneMinAY{&_clsCraneCam, "_minAngleYOffset"};
il2cpp::AutoField _offCraneMaxAY{&_clsCraneCam, "_maxAngleYOffset"};
il2cpp::AutoField _offCraneCamController{&_clsCraneCam, "_cameraController"};

il2cpp::AutoField _offCamCtrlAddRot{&_clsPanoramaCamCtrl, "_addRotation"};
il2cpp::AutoField _offCamCtrlAngleZReq{&_clsPanoramaCamCtrl, "_isAngleZRequested"};

il2cpp::AutoField _offVcamPriority{&_clsVcamBase, "m_Priority"};
il2cpp::AutoField _offVcamLookAt{&_clsVcam, "m_LookAt"};
il2cpp::AutoField _offVcamFollow{&_clsVcam, "m_Follow"};

il2cpp::AutoField _offTransBindingMode{&_clsTransposer, "m_BindingMode"};
il2cpp::AutoField _offTransFollowOffset{&_clsTransposer, "m_FollowOffset"};

il2cpp::AutoField _offCompTrackedOffset{&_clsComposer, "m_TrackedObjectOffset"};
il2cpp::AutoField _offCompHDamp{&_clsComposer, "m_HorizontalDamping"};
il2cpp::AutoField _offCompVDamp{&_clsComposer, "m_VerticalDamping"};
il2cpp::AutoField _offCompScreenY{&_clsComposer, "m_ScreenY"};
il2cpp::AutoField _offCompSoftW{&_clsComposer, "m_SoftZoneWidth"};
il2cpp::AutoField _offCompSoftH{&_clsComposer, "m_SoftZoneHeight"};

using CreateLiveLoadingParam_t = void (*)(void* self, void* fixedData, void* liveModel, const MethodInfo* method);
using SwitcherGetCount_t = int32_t (*)(void* self, const MethodInfo* method);
using SwitcherGetCam_t = void* (*)(void* self, int32_t index, const MethodInfo* method);
using LocalSaveDataRemoveCache_t = void (*)(void* label, const MethodInfo* method);
using TimeDelta_t = float (*)(const MethodInfo* method);

il2cpp::AutoMethod<CreateLiveLoadingParam_t> _fnCreateLiveLoadingParam{
    &_clsLiveSceneModel, "CreateLiveLoadingParam", 2
};
il2cpp::AutoMethod<PtrSelf_t> _fnActorGetHipRoot{&_clsVirtualActor, "get_HipRootTransform", 0};
il2cpp::AutoMethod<PtrSelf_t> _fnActorDescGetCharId{&_clsCampusActorDesc, "GetCharacterId", 0};
il2cpp::AutoMethod<PtrSelf_t> _fnActorDescGetBody{&_clsCampusActorDesc, "get_body", 0};
il2cpp::AutoMethod<TimeDelta_t> _fnTimeDeltaTime{&_clsUnityTime, "get_deltaTime", 0};
il2cpp::AutoMethod<SwitcherGetCount_t> _fnSwitcherGetCount{&_clsCameraSwitcher, "get_CameraCount", 0};
il2cpp::AutoMethod<SwitcherGetCam_t> _fnSwitcherGetCam{&_clsCameraSwitcher, "GetCamera", 1};
il2cpp::AutoMethod<VoidSelf_t> _fnDirectorStop{&_clsPlayableDirector, "Stop", 0};
il2cpp::AutoMethod<PtrSelf_t> _fnVcamGetComponentOwner{&_clsVcam, "GetComponentOwner", 0};
il2cpp::AutoMethod<VoidSelf_t> _fnVcamInvalidatePipeline{&_clsVcam, "InvalidateComponentPipeline", 0};
il2cpp::AutoMethod<VoidSelfBool_t> _fnVcamSetPrevStateValid{
    &_clsVcamBase, "set_PreviousStateIsValid", {"System.Boolean"}
};
il2cpp::AutoMethod<VoidSelfPtr_t> _fnSwitchSetInitialTransform{&_clsSwitchPanoramaCam, "SetInitialTransform", 1};
il2cpp::AutoMethod<VoidSelf_t> _fnSwitchSetupHeightCorr{
    &_clsSwitchPanoramaCam, "SetupTransformWithHeightCorrection", 0
};
il2cpp::AutoMethod<VoidSelfPtr_t> _fnGameObjectCtor{&unity::classes::GameObject, ".ctor", {"System.String"}};
il2cpp::AutoMethod<VoidSelfBool_t> _fnGameObjectSetActive{&unity::classes::GameObject, "SetActive", {"System.Boolean"}};
il2cpp::AutoMethod<BoolSelf_t> _fnGameObjectGetActiveInHierarchy{
    &unity::classes::GameObject, "get_activeInHierarchy", 0
};
il2cpp::AutoMethod<PtrSelfPtr_t> _fnGameObjectAddComponent{
    &unity::classes::GameObject, "AddComponent", {"System.Type"}
};
il2cpp::AutoMethod<VoidSelfPtr_t> _fnTransformSetParent{
    &unity::classes::Transform, "SetParent", {"UnityEngine.Transform"}
};
il2cpp::AutoMethod<PtrSelfPtr_t> _fnTransformFind{&unity::classes::Transform, "Find", {"System.String"}};
il2cpp::AutoMethod<TransformSetVec3_t> _fnTransformSetPos{&unity::classes::Transform, "set_position", 1};
il2cpp::AutoMethod<TransformSetVec3_t> _fnTransformSetLocalPos{&unity::classes::Transform, "set_localPosition", 1};
il2cpp::AutoMethod<TransformSetVec3_t> _fnTransformSetLocalEuler{&unity::classes::Transform, "set_localEulerAngles", 1};
il2cpp::AutoMethod<VoidSelfBool_t> _fnRigidbodySetIsKinematic{&_clsRigidbody, "set_isKinematic", {"System.Boolean"}};
il2cpp::AutoMethod<VoidSelfFloat_t> _fnSphereColliderSetRadius{&_clsSphereCollider, "set_radius", {"System.Single"}};

// ==================== Internal State ====================
PanoramaSession session;
void* patchedFixedData = nullptr;
int32_t savedOrigLiveType = 0;
bool localSaveProtectionReady = false;
LocalSaveDataRemoveCache_t _fnLocalSaveRemoveCache = nullptr;
const MethodInfo* _methodLocalSaveRemoveCache = nullptr;

// ==================== Hook Declarations & Orig ====================
void LiveSceneModel_ctor_Hook(void* self, bool isTutorialLive, void* liveFixedData, const MethodInfo* method);
decltype(&LiveSceneModel_ctor_Hook) LiveSceneModel_ctor_Orig = nullptr;

void LivePanoramaModel_ctor_Hook(void* self, void* musicId, const MethodInfo* method);
decltype(&LivePanoramaModel_ctor_Hook) LivePanoramaModel_ctor_Orig = nullptr;

void LocalSaveData_Save_Hook(void* self, void* label, const MethodInfo* method);
decltype(&LocalSaveData_Save_Hook) LocalSaveData_Save_Orig = nullptr;

void LiveScene_InitModel_Hook(void* self, const MethodInfo* method);
decltype(&LiveScene_InitModel_Hook) LiveScene_InitModel_Orig = nullptr;

bool Live3DC_SetTimelineCamPred_Hook(void* self, void* switcher, const MethodInfo* method);
decltype(&Live3DC_SetTimelineCamPred_Hook) Live3DC_SetTimelineCamPred_Orig = nullptr;

bool TimelineCtrl_HasCamHolder_Hook(void* self, const MethodInfo* method);
decltype(&TimelineCtrl_HasCamHolder_Hook) TimelineCtrl_HasCamHolder_Orig = nullptr;

void PanoramaMgr_LateUpdate_Hook(void* self, const MethodInfo* method);
decltype(&PanoramaMgr_LateUpdate_Hook) PanoramaMgr_LateUpdate_Orig = nullptr;

void PanoramaMgr_OnFinalize_Hook(void* self, const MethodInfo* method);
decltype(&PanoramaMgr_OnFinalize_Hook) PanoramaMgr_OnFinalize_Orig = nullptr;

void LiveScene_SwitchCam_Hook(void* self, int32_t type, int32_t index, bool isInitialSet, const MethodInfo* method);
decltype(&LiveScene_SwitchCam_Hook) LiveScene_SwitchCam_Orig = nullptr;

void TimelineCtrl_SetUserCam_Hook(void* self, void* camera, const MethodInfo* method);
decltype(&TimelineCtrl_SetUserCam_Hook) TimelineCtrl_SetUserCam_Orig = nullptr;

void UpdateFocusFollowOffsets(float dt, bool snap);
void CycleFocusActor(int32_t delta);
void RestorePatchedFixedData();
void ResetPanoramaLiveState();

// ==================== Auto Registration ====================
AutoHookMethod _regLiveSceneModelCtor{
    &_clsLiveSceneModel,
    ".ctor",
    {"System.Boolean", "Campus.Live.Data.LiveFixedData"},
    LiveSceneModel_ctor_Hook,
    &LiveSceneModel_ctor_Orig
};

AutoHookMethod _regLivePanoramaModelCtor{
    &_clsLivePanoramaCamModel, ".ctor", {"System.String"}, LivePanoramaModel_ctor_Hook, &LivePanoramaModel_ctor_Orig
};

AutoHookMethod _regLiveSceneInitModel{
    &_clsLiveScenePresenter, "InitializeModel", 0, LiveScene_InitModel_Hook, &LiveScene_InitModel_Orig
};

AutoHookMethod _regTimelineHasCamHolder{
    &_clsTimelineCtrl, "get_HasCameraHolder", 0, TimelineCtrl_HasCamHolder_Hook, &TimelineCtrl_HasCamHolder_Orig
};

AutoHookMethod _regPanoramaMgrLateUpdate{
    &_clsPanoramaManager, "LateUpdate", 0, PanoramaMgr_LateUpdate_Hook, &PanoramaMgr_LateUpdate_Orig
};

AutoHookMethod _regPanoramaMgrOnFinalize{
    &_clsPanoramaManager, "OnFinalize", 0, PanoramaMgr_OnFinalize_Hook, &PanoramaMgr_OnFinalize_Orig
};

AutoHookMethod _regLiveSceneSwitchCam{
    &_clsLiveScenePresenter, "SwitchPanoramaCamera", 3, LiveScene_SwitchCam_Hook, &LiveScene_SwitchCam_Orig
};

AutoHookMethod _regTimelineSetUserCam{
    &_clsTimelineCtrl,
    "SetUserCamera",
    {"Campus.Common.Panorama.SwitchPanoramaCamera"},
    TimelineCtrl_SetUserCam_Hook,
    &TimelineCtrl_SetUserCam_Orig
};

// ==================== Implementation & Slices ====================

// -------------------- Manual Hooks & Lifecycle Subscriptions --------------------

InitResult InitLocalSaveSuppression() {
    if (!_clsLivePanoramaSaveData.klass) {
        return std::unexpected("LivePanoramaLocalSaveData class unresolved");
    }

    void* saveTarget = nullptr;
    for (il2cpp::Class* cls = il2cpp::class_get_parent(_clsLivePanoramaSaveData.klass);
         cls && (!saveTarget || !_fnLocalSaveRemoveCache); cls = il2cpp::class_get_parent(cls)) {
        void* iter = nullptr;
        while (MethodInfo* candidateMethod = il2cpp::class_get_methods(cls, &iter)) {
            const char* name = il2cpp::method_get_name(candidateMethod);
            if (!name || il2cpp::method_get_param_count(candidateMethod) != 1) continue;
            const bool isStatic = (il2cpp::method_get_flags(candidateMethod, nullptr) & il2cpp::kStaticFlag) != 0;
            const std::string_view sv(name);
            if (!saveTarget && sv == "Save" && !isStatic) {
                saveTarget = il2cpp::MethodPointer(candidateMethod);
            } else if (!_fnLocalSaveRemoveCache && sv == "RemoveCache" && isStatic) {
                _methodLocalSaveRemoveCache = candidateMethod;
                _fnLocalSaveRemoveCache =
                    reinterpret_cast<LocalSaveDataRemoveCache_t>(il2cpp::MethodPointer(candidateMethod));
            }
            if (saveTarget && _fnLocalSaveRemoveCache) break;
        }
    }

    if (!saveTarget) return std::unexpected("LocalSaveData<LivePanoramaLocalSaveData>.Save not found");
    if (!_fnLocalSaveRemoveCache || !_methodLocalSaveRemoveCache) {
        return std::unexpected("LocalSaveData<LivePanoramaLocalSaveData>.RemoveCache not found");
    }
    InitResult r = QueueManualHook(
        saveTarget, LocalSaveData_Save_Hook, &LocalSaveData_Save_Orig, "LocalSaveData<LivePanoramaLocalSaveData>.Save"
    );
    localSaveProtectionReady = r.has_value() && LocalSaveData_Save_Orig != nullptr;
    return r;
}

AutoInit _initLocalSaveSuppression{InitLocalSaveSuppression};

InitResult InitTimelineCameraSwitcherPredHook() {
    if (!_clsLive3DPresenterC.klass) {
        return std::unexpected("Live3DPresenter.<>c class unresolved");
    }

    void* target = nullptr;
    int matchCount = 0;
    void* iter = nullptr;
    while (MethodInfo* candidateMethod = il2cpp::class_get_methods(_clsLive3DPresenterC.klass, &iter)) {
        const char* name = il2cpp::method_get_name(candidateMethod);
        if (!name || !std::string_view(name).starts_with("<SetTimelineObjectsAsync>b__")) continue;
        if (il2cpp::method_get_param_count(candidateMethod) != 1 ||
            !il2cpp::MethodReturns(candidateMethod, "System.Boolean"))
            continue;
        if (!il2cpp::MethodParamMatches(candidateMethod, 0, "Campus.Common.CampusCameraSwitcher")) continue;

        ++matchCount;
        if (!target) target = il2cpp::MethodPointer(candidateMethod);
    }

    if (matchCount != 1 || !target) {
        return std::unexpected(
            std::format(
                "Live3DPresenter.<>c.<SetTimelineObjectsAsync>b__(CampusCameraSwitcher) matchCount={}", matchCount
            )
        );
    }
    return QueueManualHook(
        target, Live3DC_SetTimelineCamPred_Hook, &Live3DC_SetTimelineCamPred_Orig,
        "Live3DPresenter.<>c.<SetTimelineObjectsAsync>b__(CampusCameraSwitcher)"
    );
}

AutoInit _initTimelineCameraPred{InitTimelineCameraSwitcherPredHook};

AutoInit _subPanoramaHotkeyAndLifecycle{[] {
    InitDroneController();

    HookEngine::KeyDown.subscribe(
        [](const KeyEvent& e) {
            if (e.isRepeat || !Config::enabled) return;
            if (!session.forcedPanorama || !LifecycleState::IsLiveActive()) return;

            if (e.key == 'F' && e.ctrl && !e.shift && !e.alt) {
                bool next = !Config::PanoramaFocusFollowActor;
                Config::PanoramaFocusFollowActor = next;
                Config::SaveConfig();
                UpdateFocusFollowOffsets(0.0f, true);
                GlobalToast::ShowWithTag(
                    L"FOCUS", next ? L"Actor Facing" : L"World +Z",
                    next ? GlobalToast::Tone::Success : GlobalToast::Tone::Neutral, 1400
                );
                log_write<kLog>(L"[panorama] Focus follow mode -> {}\n", next ? L"ActorFacing" : L"WorldPlusZ");
            } else if (e.key == VK_TAB && !e.ctrl && !e.alt) {
                CycleFocusActor(e.shift ? -1 : 1);
            }
        },
        20
    );

    HookEngine::ConfigChanged.subscribe([] {
        if (session.forcedPanorama && LifecycleState::IsLiveActive()) {
            UpdateFocusFollowOffsets(0.0f, true);
        } else if (!LifecycleState::IsLiveActive()) {
            RestorePatchedFixedData();
        }
    });

    LifecycleState::SceneChanged.subscribe([](bool isLive, bool /*isAdv*/) {
        static bool prevIsLive = false;
        if (prevIsLive && !isLive) {
            GlobalToast::Hide();
            RestorePatchedFixedData();
            ResetPanoramaLiveState();
        }
        prevIsLive = isLive;
    });
}};

// -------------------- Actor Identity & Stage Anchors --------------------

SyntheticActorEntry* CurrentActor() {
    if (session.targetActorIndex < 0 || session.targetActorIndex >= static_cast<int32_t>(session.actors.size())) {
        return nullptr;
    }
    return &session.actors[session.targetActorIndex];
}

float DistSq(const Vector3& a, const Vector3& b) {
    float dx = a.x - b.x;
    float dy = a.y - b.y;
    float dz = a.z - b.z;
    return dx * dx + dy * dy + dz * dz;
}

Vector3 LookAtTargetEuler(Vector3 camPos, Vector3 targetPos) {
    float dx = targetPos.x - camPos.x;
    float dy = targetPos.y - camPos.y;
    float dz = targetPos.z - camPos.z;
    float yaw = std::atan2(dx, dz) * CameraInput::kRadToDeg;
    if (yaw < 0.0f) yaw += 360.0f;
    float pitch = -std::atan2(dy, std::sqrt(dx * dx + dz * dz)) * CameraInput::kRadToDeg;
    return {pitch, yaw, 0.0f};
}

Vector3 ComputeOpenFrontFromMainCam(Vector3 targetPos) {
    if (void* mainCam = _fnGetMainCamera(nullptr)) {
        if (void* mainTr = unity::GetComponentTransform(mainCam); unity::GetNativePtr(mainTr)) {
            Vector3 camPos{};
            _fnTransformGetPos(&camPos, mainTr, nullptr);
            float dx = camPos.x - targetPos.x;
            float dz = camPos.z - targetPos.z;
            float len = std::sqrt(dx * dx + dz * dz);
            if (len > 0.4f) return {dx / len, 0.0f, dz / len};
        }
    }
    return {0.0f, 0.0f, 1.0f};
}

bool GetActorEntryPos(const SyntheticActorEntry& entry, Vector3& outPos) {
    if (unity::GetNativePtr(entry.headTr)) {
        _fnTransformGetPos(&outPos, entry.headTr, nullptr);
        return true;
    }
    if (unity::GetNativePtr(entry.rootTr)) {
        _fnTransformGetPos(&outPos, entry.rootTr, nullptr);
        outPos.y += 1.35f;
        return true;
    }
    return false;
}

bool GetCurrentIdolAnchorPos(Vector3& outPos) {
    auto* actor = CurrentActor();
    return actor && GetActorEntryPos(*actor, outPos);
}

bool IdolMovedFarFrom(const Vector3& anchorPos, float thresholdMeters) {
    Vector3 curPos{};
    return GetCurrentIdolAnchorPos(curPos) && DistSq(curPos, anchorPos) > (thresholdMeters * thresholdMeters);
}

StageAnchor GetIdolStageAnchor() {
    StageAnchor anchor{};
    anchor.valid = GetCurrentIdolAnchorPos(anchor.pos);
    anchor.floorY = anchor.pos.y - 1.35f;
    anchor.front = ComputeOpenFrontFromMainCam(anchor.pos);
    anchor.right = {anchor.front.z, 0.0f, -anchor.front.x};
    return anchor;
}

std::vector<int32_t> CollectOnStageActorIndices(bool honorCurrentTarget = true) {
    std::vector<int32_t> activeIdx;
    std::vector<Vector3> activePos;
    activeIdx.reserve(session.actors.size());
    activePos.reserve(session.actors.size());

    int32_t refVecSlot = -1;
    for (int32_t i = 0; i < static_cast<int32_t>(session.actors.size()); ++i) {
        const auto& entry = session.actors[i];
        if (!unity::GetNativePtr(entry.go) || !_fnGameObjectGetActiveInHierarchy(entry.go, nullptr)) continue;
        Vector3 pos{};
        if (!GetActorEntryPos(entry, pos)) continue;
        if (i == session.targetActorIndex) refVecSlot = static_cast<int32_t>(activeIdx.size());
        activeIdx.push_back(i);
        activePos.push_back(pos);
    }
    if (activeIdx.size() <= 1) return activeIdx;

    auto collectCluster = [&](const Vector3& ref) {
        std::vector<int32_t> cluster;
        cluster.reserve(activeIdx.size());
        for (size_t k = 0; k < activeIdx.size(); ++k) {
            const float dx = activePos[k].x - ref.x;
            const float dz = activePos[k].z - ref.z;
            if (std::abs(activePos[k].y - ref.y) <= 1.8f && (dx * dx + dz * dz) <= (15.0f * 15.0f)) {
                cluster.push_back(activeIdx[k]);
            }
        }
        return cluster;
    };

    if (honorCurrentTarget && refVecSlot >= 0) {
        auto cluster = collectCluster(activePos[refVecSlot]);
        if (!cluster.empty()) return cluster;
    }

    // Pick the densest spatial cluster so an off-stage standby actor cannot hijack the reference group.
    std::vector<int32_t> bestCluster;
    for (size_t k = 0; k < activePos.size(); ++k) {
        auto candidate = collectCluster(activePos[k]);
        if (candidate.size() > bestCluster.size()) bestCluster = std::move(candidate);
    }
    return !bestCluster.empty() ? bestCluster : activeIdx;
}

StageAnchor GetStageGroupAnchor() {
    auto onStage = CollectOnStageActorIndices();
    float minX = 1e9f, maxX = -1e9f, minZ = 1e9f, maxZ = -1e9f, sumY = 0.0f;
    int validCount = 0;
    for (int32_t idx : onStage) {
        Vector3 pos{};
        if (!GetActorEntryPos(session.actors[idx], pos)) continue;
        minX = std::min(minX, pos.x);
        maxX = std::max(maxX, pos.x);
        minZ = std::min(minZ, pos.z);
        maxZ = std::max(maxZ, pos.z);
        sumY += pos.y;
        ++validCount;
    }
    if (validCount == 0) {
        StageAnchor fallback = GetIdolStageAnchor();
        fallback.valid = false;
        return fallback;
    }

    StageAnchor anchor{};
    anchor.pos = {0.5f * (minX + maxX), sumY / static_cast<float>(validCount), 0.5f * (minZ + maxZ)};
    anchor.floorY = anchor.pos.y - 1.35f;
    const float dx = maxX - minX;
    const float dz = maxZ - minZ;
    anchor.span = std::sqrt(dx * dx + dz * dz);
    anchor.front = ComputeOpenFrontFromMainCam(anchor.pos);
    anchor.right = {anchor.front.z, 0.0f, -anchor.front.x};
    anchor.valid = true;
    return anchor;
}

void ResolveActorIdentity(SyntheticActorEntry& entry) {
    if (!unity::GetNativePtr(entry.actor) || entry.hasDescriptorIdentity) return;

    auto tryAssign = [&](std::wstring_view candidate) {
        if (candidate.empty()) return false;
        if (entry.rawId.empty()) entry.rawId.assign(candidate);
        std::wstring_view mapped = Metadata::ResolveCharacterName(candidate);
        if (!mapped.empty()) {
            entry.name.assign(mapped);
            entry.rawId.assign(candidate);
            return true;
        }
        return false;
    };

    void* actorCtrl = _dynVirtualActorControllerBase.Ref<void>(entry.actor);
    void* desc = _dynActorControllerDescriptor.Ref<void>(actorCtrl);
    if (unity::IsInstanceOf(desc, &_clsCampusActorDesc)) {
        entry.hasDescriptorIdentity = true;
        entry.name.clear();
        entry.rawId.clear();

        std::wstring_view charId = il2cpp::ManagedStringView(_fnActorDescGetCharId(desc, nullptr));
        std::wstring_view body = il2cpp::ManagedStringView(_fnActorDescGetBody(desc, nullptr));
        std::wstring_view uniqueId = static_cast<bool>(_offActorDescUniqueId)
            ? il2cpp::ManagedStringView(_offActorDescUniqueId.Ref(desc))
            : std::wstring_view{};

        if (!tryAssign(charId) && !tryAssign(body)) tryAssign(uniqueId);
        if (entry.name.empty()) entry.name = entry.rawId;
        return;
    }

    if (!entry.rawId.empty()) return;
    if (actorCtrl && tryAssign(unity::GetName(actorCtrl))) return;
    if (unity::GetNativePtr(entry.go)) tryAssign(unity::GetName(entry.go));
    if (entry.name.empty()) entry.name = entry.rawId;
}

void ApplyFocusTargetActor(int32_t index) {
    if (index < 0 || index >= static_cast<int32_t>(session.actors.size())) return;
    const auto& entry = session.actors[index];
    if (!unity::GetNativePtr(entry.actor)) return;
    session.targetActorIndex = index;

    for (const auto& rig : session.focus) {
        if (unity::GetNativePtr(rig.vcam)) {
            if (unity::GetNativePtr(entry.headTr)) {
                _offVcamFollow.Write<void*>(rig.vcam, entry.headTr);
                _offVcamLookAt.Write<void*>(rig.vcam, entry.headTr);
            }
            _fnVcamSetPrevStateValid(rig.vcam, false, nullptr);
        }
        if (unity::GetNativePtr(rig.sw) && rig.heightUtil) {
            _offHcVirtualActor.Write<void*>(rig.heightUtil, entry.actor);
            _fnSwitchSetupHeightCorr(rig.sw, nullptr);
        }
    }
    if (Config::PanoramaFocusFollowActor) UpdateFocusFollowOffsets(0.0f, true);
    session.hasCraneAnchor = false;
}

void CycleFocusActor(int32_t delta) {
    auto onStage = CollectOnStageActorIndices();
    if (onStage.empty()) return;

    int32_t curSlot = -1;
    for (int32_t i = 0; i < static_cast<int32_t>(onStage.size()); ++i) {
        if (onStage[i] == session.targetActorIndex) {
            curSlot = i;
            break;
        }
    }
    const int32_t actorCount = static_cast<int32_t>(onStage.size());
    const int32_t nextSlot = (curSlot < 0) ? 0 : ((curSlot + delta) % actorCount + actorCount) % actorCount;
    const int32_t nextIdx = onStage[nextSlot];
    if (nextIdx == session.targetActorIndex && actorCount <= 1) return;

    ApplyFocusTargetActor(nextIdx);
    auto& target = session.actors[nextIdx];
    ResolveActorIdentity(target);
    log_write<kLog>(
        L"[panorama] Switched target actor -> #{} \"{}\" (id={}, onStage {}/{}, total={})\n", nextIdx + 1, target.name,
        target.rawId, nextSlot + 1, actorCount, session.actors.size()
    );
    std::wstring label = !target.name.empty() ? target.name : std::format(L"Actor #{}", nextIdx + 1);
    GlobalToast::ShowWithTag(
        L"TARGET", std::format(L"{} ({}/{})", label, nextSlot + 1, actorCount), GlobalToast::Tone::Neutral, 1400
    );
}

void UpdateFocusFollowOffsets(float dt, bool snap) {
    Vector3 front{0.0f, 0.0f, 1.0f};
    if (Config::PanoramaFocusFollowActor) {
        auto* actor = CurrentActor();
        void* tr = (actor && unity::GetNativePtr(actor->actor)) ? _fnActorGetHipRoot(actor->actor, nullptr) : nullptr;
        if (!unity::GetNativePtr(tr)) tr = actor ? actor->rootTr : nullptr;
        if (!unity::GetNativePtr(tr)) return;

        Vector3 euler{};
        _fnTransformGetEuler(&euler, tr, nullptr);
        float rad = euler.y * CameraInput::kDegToRad;
        float rawYaw = std::atan2(std::sin(rad), std::cos(rad));

        if (snap || !session.focusFollowInitialized) {
            session.focusActorYawLPF = rawYaw;
            session.focusCamYaw = rawYaw;
            session.focusFollowInitialized = true;
        } else {
            constexpr float kTwoPi = 6.283185307179586f;
            // Stage 1: low-pass filter beat-to-beat hip pops/twists before comparing deadzone
            constexpr float kActorFilterSpeed = 2.5f;
            // Stage 2: ignore normal sway within ±18 deg; gently orbit beyond deadzone capped at 50 deg/s
            constexpr float kDeadzoneRad = 18.0f * CameraInput::kDegToRad;
            constexpr float kCamFollowSpeed = 2.2f;
            constexpr float kMaxYawRateRad = 50.0f * CameraInput::kDegToRad;

            float safeDt = std::clamp(dt, 0.0f, 0.05f);
            float rawDiff = std::remainder(rawYaw - session.focusActorYawLPF, kTwoPi);
            session.focusActorYawLPF = std::remainder(
                session.focusActorYawLPF + rawDiff * (1.0f - std::exp(-kActorFilterSpeed * safeDt)), kTwoPi
            );

            float err = std::remainder(session.focusActorYawLPF - session.focusCamYaw, kTwoPi);
            if (std::abs(err) > kDeadzoneRad) {
                float excess = err - std::copysign(kDeadzoneRad, err);
                float maxStep = kMaxYawRateRad * safeDt;
                float step = std::clamp(excess * (1.0f - std::exp(-kCamFollowSpeed * safeDt)), -maxStep, maxStep);
                session.focusCamYaw = std::remainder(session.focusCamYaw + step, kTwoPi);
            }
        }
        front = {std::sin(session.focusCamYaw), 0.0f, std::cos(session.focusCamYaw)};
    } else {
        session.focusFollowInitialized = false;
        session.focusActorYawLPF = 0.0f;
        session.focusCamYaw = 0.0f;
    }

    for (size_t i = 0; i < 3; ++i) {
        if (!unity::GetNativePtr(session.focus[i].transposer)) continue;
        Vector3 offset{front.x * kFocusFollowDist[i], kFocusFollowY[i], front.z * kFocusFollowDist[i]};
        _offTransFollowOffset.Write<Vector3>(session.focus[i].transposer, offset);
    }
}

// -------------------- Crane / Stage / Drone Anchoring --------------------

void ApplyStageAnchorToCraneOrStage(void* rig, Vector3 camPos, Vector3 targetPos, float minY, float maxY) {
    if (!unity::GetNativePtr(rig)) return;
    void* tr = unity::GetComponentTransform(rig);
    if (!unity::GetNativePtr(tr)) return;

    Vector3 euler = LookAtTargetEuler(camPos, targetPos);
    _fnTransformSetPos(tr, &camPos, nullptr);
    _fnTransformSetLocalEuler(tr, &euler, nullptr);
    _offCraneMinY.Write<float>(rig, minY);
    _offCraneMaxY.Write<float>(rig, maxY);
    _fnSwitchSetInitialTransform(rig, tr, nullptr);

    if (void* camCtrl = _offCraneCamController.Ref(rig)) {
        _offCamCtrlAddRot.Write<Vector3>(camCtrl, {0.0f, 0.0f, 0.0f});
        _offCamCtrlAngleZReq.Write<uint8_t>(camCtrl, 0);
    }
}

void RepositionCraneOrStageRigs(int32_t type, bool refreshFront) {
    const bool isStage = (type == kPanoramaCameraTypeStage);
    StageAnchor anchor = isStage ? GetStageGroupAnchor() : GetIdolStageAnchor();
    if (refreshFront) {
        session.lastOpenFront = anchor.front;
    } else {
        anchor.front = session.lastOpenFront;
        anchor.right = {anchor.front.z, 0.0f, -anchor.front.x};
    }

    float dist = isStage ? (2.8f + std::clamp(anchor.span * 0.45f, 0.0f, 3.5f)) : 2.6f;
    float side = isStage ? (2.2f + std::clamp(anchor.span * 0.25f, 0.0f, 1.5f)) : 2.0f;
    float camY = anchor.floorY + (isStage ? 1.45f : 2.4f);
    float minY = anchor.floorY + (isStage ? 1.45f : 0.8f);
    float maxY = anchor.floorY + (isStage ? 1.45f : 4.5f);

    Vector3 base{anchor.pos.x + anchor.front.x * dist, camY, anchor.pos.z + anchor.front.z * dist};
    Vector3 posL{base.x + anchor.right.x * side, camY, base.z + anchor.right.z * side};
    Vector3 posR{base.x - anchor.right.x * side, camY, base.z - anchor.right.z * side};
    Vector3 lookTarget{anchor.pos.x, anchor.pos.y - 0.15f, anchor.pos.z};

    auto& rigs = isStage ? session.stageCams : session.craneCams;
    ApplyStageAnchorToCraneOrStage(rigs[0], posL, lookTarget, minY, maxY);
    ApplyStageAnchorToCraneOrStage(rigs[1], posR, lookTarget, minY, maxY);

    if (isStage) {
        session.stageAnchorPos = anchor.pos;
        session.hasStageAnchor = true;
        log_write<kLog>(
            L"[panorama] Anchored Stage to group center=({:.2f},{:.2f},{:.2f}) span={:.2f} floorY={:.2f}\n",
            anchor.pos.x, anchor.pos.y, anchor.pos.z, anchor.span, anchor.floorY
        );
    } else {
        session.craneAnchorPos = anchor.pos;
        session.hasCraneAnchor = true;
        log_write<kLog>(
            L"[panorama] Anchored Crane to actor#{} pos=({:.2f},{:.2f},{:.2f}) floorY={:.2f} front=({:.2f},{:.2f})\n",
            session.targetActorIndex + 1, anchor.pos.x, anchor.pos.y, anchor.pos.z, anchor.floorY, anchor.front.x,
            anchor.front.z
        );
    }
}

void ComputeDroneIdolAnchor(Vector3& outPos, Vector3& outEuler, bool refreshFront, Vector3* outIdolPos = nullptr) {
    StageAnchor a = GetIdolStageAnchor();
    Vector3 front = refreshFront ? (session.lastOpenFront = a.front) : session.lastOpenFront;
    outPos = {a.pos.x + front.x * 2.7f, a.floorY + 1.45f, a.pos.z + front.z * 2.7f};
    outEuler = LookAtTargetEuler(outPos, {a.pos.x, a.pos.y - 0.15f, a.pos.z});
    if (outIdolPos) *outIdolPos = a.pos;
}

// -------------------- Synthetic Panorama Rig Assembly --------------------

void* AddComponentByClass(void* gameObject, const il2cpp::AutoClass& cls) {
    if (!gameObject) return nullptr;
    void* typeObj = il2cpp::GetTypeObject(cls);
    return typeObj ? _fnGameObjectAddComponent(gameObject, typeObj, nullptr) : nullptr;
}

void ConfigureVirtualCameraLens(void* vcam, float fov, float nearClip, float farClip, float focalLength) {
    _offVcamPriority.Write<int32_t>(vcam, -100);
    if (auto* lens = _offVcamLens.Ptr<CinemachineLensSettings>(vcam)) {
        lens->fieldOfView = fov;
        lens->nearClipPlane = nearClip;
        lens->farClipPlane = farClip;
        lens->focalLength = focalLength;
    }
}

void ConfigureSwitchBase(
    void* sw, void* vcam, int32_t cameraType, float zoomMin, float zoomMax, float eyeOutV, float eyeInV, float eyeOutH,
    float eyeInH
) {
    _offSwitchVirtualCamera.Write<void*>(sw, vcam);
    _offSwitchCameraType.Write<int32_t>(sw, cameraType);
    _offSwitchZoomMin.Write<float>(sw, zoomMin);
    _offSwitchZoomMax.Write<float>(sw, zoomMax);
    _offSwitchEyeOutV.Write<float>(sw, eyeOutV);
    _offSwitchEyeInV.Write<float>(sw, eyeInV);
    _offSwitchEyeOutH.Write<float>(sw, eyeOutH);
    _offSwitchEyeInH.Write<float>(sw, eyeInH);
}

void* CreateInactiveRigGameObject(const char* name, void* parentTransform, Vector3 localPos, Vector3 localEuler) {
    void* go = il2cpp::NewObject(unity::classes::GameObject);
    if (!go) return nullptr;
    _fnGameObjectCtor(go, il2cpp::NewString(name), nullptr);
    _fnGameObjectSetActive(go, false, nullptr);

    if (void* tr = unity::GetGameObjectTransform(go)) {
        if (parentTransform) _fnTransformSetParent(tr, parentTransform, nullptr);
        _fnTransformSetLocalPos(tr, &localPos, nullptr);
        _fnTransformSetLocalEuler(tr, &localEuler, nullptr);
    }
    return go;
}

void* CreateSwitchCameraArray(void* const* items, size_t count) {
    il2cpp::Array* arr = il2cpp::NewArray(_clsSwitchPanoramaCam, count);
    if (!arr) return nullptr;
    auto slots = il2cpp::GetArraySpan<void*>(arr);
    for (size_t i = 0; i < slots.size() && i < count; ++i)
        slots[i] = items[i];
    return arr;
}

struct FocusSpec {
    const char* name;
    Vector3 localPos;
    Vector3 localEuler;
    float focalLength;
    float zoomMin;
    float zoomMax;
    Vector3 followOffset;
    Vector3 trackedOffset;
    float damping;
    float screenY;
    float softW;
    float softH;
};

constexpr FocusSpec kFocusSpecs[3] = {
    {
        .name = "GkmSyntheticFocus_Bust",
        .localPos = {-0.0686f, 1.3546f, 0.6095f},
        .localEuler = {0.764f, 180.0f, 0.0f},
        .focalLength = 100.0f,
        .zoomMin = 50.0f,
        .zoomMax = 280.0f,
        .followOffset = {0.0f, kFocusFollowY[0], kFocusFollowDist[0]},
        .trackedOffset = {0.0f, -0.17f, 0.0f},
        .damping = 0.5f,
        .screenY = 0.500f,
        .softW = 0.803f,
        .softH = 0.804f,
    },
    {
        .name = "GkmSyntheticFocus_Waist",
        .localPos = {-0.0686f, 1.4046f, 1.6095f},
        .localEuler = {2.687f, 180.0f, 0.0f},
        .focalLength = 80.0f,
        .zoomMin = 55.0f,
        .zoomMax = 180.0f,
        .followOffset = {0.0f, kFocusFollowY[1], kFocusFollowDist[1]},
        .trackedOffset = {0.0f, -0.14f, 0.0f},
        .damping = 2.0f,
        .screenY = 0.397f,
        .softW = 0.560f,
        .softH = 0.381f,
    },
    {
        .name = "GkmSyntheticFocus_Full",
        .localPos = {-0.0686f, 1.3046f, 2.6095f},
        .localEuler = {6.300f, 180.0f, 0.0f},
        .focalLength = 40.0f,
        .zoomMin = 28.0f,
        .zoomMax = 120.0f,
        .followOffset = {0.0f, kFocusFollowY[2], kFocusFollowDist[2]},
        .trackedOffset = {0.0f, -0.20f, 0.0f},
        .damping = 2.0f,
        .screenY = 0.316f,
        .softW = 0.537f,
        .softH = 0.445f,
    },
};

struct CranePairSpec {
    const char* names[2];
    int32_t cameraType;
    float focalLength;
    float zoomMin;
    float zoomMax;
    float minAX;
    float maxAX;
};

constexpr CranePairSpec kCraneSpec{
    .names = {"GkmSyntheticCrane_Left", "GkmSyntheticCrane_Right"},
    .cameraType = kPanoramaCameraTypeCrane,
    .focalLength = 40.0f,
    .zoomMin = 28.0f,
    .zoomMax = 280.0f,
    .minAX = -35.0f,
    .maxAX = 45.0f,
};

constexpr CranePairSpec kStageSpec{
    .names = {"GkmSyntheticStage_Left", "GkmSyntheticStage_Right"},
    .cameraType = kPanoramaCameraTypeStage,
    .focalLength = 65.0f,
    .zoomMin = 35.0f,
    .zoomMax = 280.0f,
    .minAX = -30.0f,
    .maxAX = 30.0f,
};

void* CreateFocusRig(void* parentTr, void* actor0, void* headTr, const FocusSpec& spec, size_t slotIndex) {
    void* go = CreateInactiveRigGameObject(spec.name, parentTr, spec.localPos, spec.localEuler);
    if (!go) return nullptr;

    void* vcam = AddComponentByClass(go, _clsVcam);
    void* sw = AddComponentByClass(go, _clsSwitchPanoramaCam);
    if (!vcam || !sw) return nullptr;

    auto& slot = session.focus[slotIndex];
    slot.sw = sw;
    slot.vcam = vcam;

    ConfigureVirtualCameraLens(vcam, 40.0f, 0.1f, 5000.0f, spec.focalLength);
    _offVcamFollow.Write<void*>(vcam, headTr);
    _offVcamLookAt.Write<void*>(vcam, headTr);

    // Build Cinemachine pipeline children before activating; untouched fields keep Cinemachine .ctor defaults.
    if (void* cmGo = unity::GetGameObject(_fnVcamGetComponentOwner(vcam, nullptr))) {
        if (void* trans = AddComponentByClass(cmGo, _clsTransposer)) {
            _offTransBindingMode.Write<int32_t>(trans, kBindingModeWorldSpace);
            _offTransFollowOffset.Write<Vector3>(trans, spec.followOffset);
            slot.transposer = trans;
        }
        if (void* comp = AddComponentByClass(cmGo, _clsComposer)) {
            _offCompTrackedOffset.Write<Vector3>(comp, spec.trackedOffset);
            _offCompHDamp.Write<float>(comp, spec.damping);
            _offCompVDamp.Write<float>(comp, spec.damping);
            _offCompScreenY.Write<float>(comp, spec.screenY);
            _offCompSoftW.Write<float>(comp, spec.softW);
            _offCompSoftH.Write<float>(comp, spec.softH);
        }
        _fnVcamInvalidatePipeline(vcam, nullptr);
    }

    ConfigureSwitchBase(sw, vcam, kPanoramaCameraTypeFocus, spec.zoomMin, spec.zoomMax, 40.0f, 20.0f, 80.0f, 60.0f);
    if (actor0) {
        if (void* hc = il2cpp::NewObject(_clsHeightCorrectionUtil)) {
            _offHcVirtualActor.Write<void*>(hc, actor0);
            _offHcType.Write<int32_t>(hc, kHeightCorrectionActorRelativeScale);
            _offHcInitPos.Write<Vector3>(hc, spec.localPos);
            _offHcInitAngle.Write<Vector3>(hc, spec.localEuler);
            _offHcSaved.Write<uint8_t>(hc, 1);
            _offSwitchHeightUtil.Write<void*>(sw, hc);
            slot.heightUtil = hc;
        }
    }

    _fnGameObjectSetActive(go, true, nullptr);
    return sw;
}

void CreateCraneOrStagePair(void* parentTr, const CranePairSpec& spec, void* outRigs[2]) {
    for (size_t i = 0; i < 2; ++i) {
        outRigs[i] = nullptr;
        void* go = CreateInactiveRigGameObject(spec.names[i], parentTr, {}, {});
        if (!go) continue;

        void* vcam = AddComponentByClass(go, _clsVcam);
        void* crane = AddComponentByClass(go, _clsCraneCam);
        if (!vcam || !crane) continue;

        ConfigureVirtualCameraLens(vcam, 40.0f, 0.1f, 5000.0f, spec.focalLength);
        ConfigureSwitchBase(crane, vcam, spec.cameraType, spec.zoomMin, spec.zoomMax, 70.0f, 60.0f, 70.0f, 60.0f);

        // Yaw limit ±360 avoids 0/360 wrap snap in PanoramaCraneActivityController.ClampAngleLimit.
        _offCraneSpeed.Write<float>(crane, 8.0f);
        _offCraneMinAX.Write<float>(crane, spec.minAX);
        _offCraneMaxAX.Write<float>(crane, spec.maxAX);
        _offCraneMinAY.Write<float>(crane, -360.0f);
        _offCraneMaxAY.Write<float>(crane, 360.0f);

        _fnGameObjectSetActive(go, true, nullptr);
        outRigs[i] = crane;
    }
    RepositionCraneOrStageRigs(spec.cameraType, true);
}

void* CreateDroneRig(void* parentTr, Vector3 idolPos, float floorY) {
    Vector3 initPos{idolPos.x, floorY + 1.35f, idolPos.z + 2.7f};
    void* droneGo =
        CreateInactiveRigGameObject("GkmSyntheticDrone", parentTr, initPos, LookAtTargetEuler(initPos, idolPos));
    if (!droneGo) return nullptr;

    void* vcam = AddComponentByClass(droneGo, _clsVcam);
    void* rb = AddComponentByClass(droneGo, _clsRigidbody);
    void* col = AddComponentByClass(droneGo, _clsSphereCollider);
    void* drone = AddComponentByClass(droneGo, _clsDroneCam);
    if (!vcam || !rb || !col || !drone) return nullptr;

    _fnRigidbodySetIsKinematic(rb, true, nullptr);
    _fnSphereColliderSetRadius(col, 0.2f, nullptr);
    ConfigureVirtualCameraLens(vcam, 45.0f, 0.05f, 1000.0f, 50.0f);
    ConfigureSwitchBase(drone, vcam, kPanoramaCameraTypeDrone, 28.0f, 280.0f, 80.0f, 70.0f, 105.0f, 80.0f);

    _offDroneMinY.Write<float>(drone, -100.0f);
    _offDroneMaxY.Write<float>(drone, 100.0f);
    _offDroneSpeed.Write<float>(drone, 8.0f);

    _fnGameObjectSetActive(droneGo, true, nullptr);
    return drone;
}

bool EnsureSyntheticPanoramaRigs(void* timelineController) {
    if (!timelineController) return false;
    if (TimelineCtrl_HasCamHolder_Orig(timelineController, nullptr)) {
        log_write<kLog>(L"[panorama] Stage already has PanoramaCameraHolder\n");
        return true;
    }

    void* controllerGo = unity::GetGameObject(timelineController);
    void* controllerTr = unity::GetGameObjectTransform(controllerGo);
    if (!controllerGo || !controllerTr) {
        log_write<kLog>(L"[panorama] Failed to get timeline GameObject/Transform\n");
        return false;
    }

    void* virtualActors = _offTimelineVirtualActors.Ref(timelineController);
    int actorCount = il2cpp::GetListLength(virtualActors);
    session.actors.clear();
    for (int i = 0; i < actorCount; ++i) {
        void* actor = il2cpp::GetListAt(virtualActors, i);
        if (!actor) continue;
        void* rootTr = unity::GetComponentTransform(actor);
        void* headTr = rootTr ? _fnTransformFind(rootTr, il2cpp::NewString("Head"), nullptr) : nullptr;
        session.actors.push_back({
            .actor = actor,
            .rootTr = rootTr,
            .headTr = headTr,
            .go = unity::GetGameObject(actor),
        });
    }

    // Pick initial target from the main on-stage cluster so off-stage VirtualActor_00 standby doesn't steal
    // focus/anchor.
    auto onStage = CollectOnStageActorIndices(false);
    session.targetActorIndex = !onStage.empty() ? onStage[0] : 0;
    auto* initActor = CurrentActor();
    void* actor0 = initActor ? initActor->actor : nullptr;
    void* headTr = initActor ? initActor->headTr : nullptr;

    StageAnchor idolAnchor = GetIdolStageAnchor();
    session.lastOpenFront = idolAnchor.front;
    log_write<kLog>(
        L"[panorama] VirtualActors total={} onStage={} initActor=#{} idolPos=({:.2f},{:.2f},{:.2f}) floorY={:.2f}\n",
        actorCount, onStage.size(), session.targetActorIndex + 1, idolAnchor.pos.x, idolAnchor.pos.y, idolAnchor.pos.z,
        idolAnchor.floorY
    );

    void* drone = CreateDroneRig(controllerTr, idolAnchor.pos, idolAnchor.floorY);
    if (!drone) {
        log_write<kLog>(L"[panorama] Failed to create synthetic Drone rig\n");
        return false;
    }
    session.droneCam = drone;

    void* focusCams[3]{};
    if (headTr) {
        for (size_t i = 0; i < 3; ++i) {
            focusCams[i] = CreateFocusRig(controllerTr, actor0, headTr, kFocusSpecs[i], i);
        }
        if (Config::PanoramaFocusFollowActor) UpdateFocusFollowOffsets(0.0f, true);
    }

    CreateCraneOrStagePair(controllerTr, kCraneSpec, session.craneCams);
    CreateCraneOrStagePair(controllerTr, kStageSpec, session.stageCams);

    void* holder = AddComponentByClass(controllerGo, _clsPanoramaHolder);
    if (!holder) {
        log_write<kLog>(L"[panorama] Failed to add PanoramaCameraHolder\n");
        return false;
    }

    _offHolderDroneCamera.Write<void*>(holder, drone);
    if (headTr) _offHolderFocusCameras.Write<void*>(holder, CreateSwitchCameraArray(focusCams, 3));
    _offHolderCraneCameras.Write<void*>(holder, CreateSwitchCameraArray(session.craneCams, 2));
    _offHolderStageCameras.Write<void*>(holder, CreateSwitchCameraArray(session.stageCams, 2));

    bool hasHolder = TimelineCtrl_HasCamHolder_Orig(timelineController, nullptr);
    log_write<kLog>(
        L"[panorama] Synthetic rigs attached: holder={:p} drone={:p} focus=[{:p},{:p},{:p}] crane=[{:p},{:p}] "
        L"stage=[{:p},{:p}] hasHolder={}\n",
        holder, drone, focusCams[0], focusCams[1], focusCams[2], session.craneCams[0], session.craneCams[1],
        session.stageCams[0], session.stageCams[1], static_cast<int>(hasHolder)
    );
    return hasHolder;
}

// -------------------- Lifecycle & Panorama Hooks --------------------

void RestorePatchedFixedData() {
    if (!patchedFixedData) return;
    _offLiveType.Write<int32_t>(patchedFixedData, savedOrigLiveType);
    log_write<kLog>(L"[panorama] Restored LiveFixedData._LiveType -> {}\n", savedOrigLiveType);
    patchedFixedData = nullptr;
    savedOrigLiveType = 0;
}

void ResetPanoramaLiveState() {
    ResetDroneFlightSession();
    session = {};
}

void CheckLocalSaveProtection() {
    if (!localSaveProtectionReady) {
        static bool warnedUnsafeSave = false;
        log_write<kLog>(
            L"[panorama] WARNING: local save isolation is not ready; official Panorama disk save may be overwritten\n"
        );

        if (!warnedUnsafeSave) {
            warnedUnsafeSave = true;
            NotifyDialog::ShowNotice(
                Lang::IsChinese() ? L"全景存档隔离未就绪" : L"Panorama save isolation inactive",
                Lang::IsChinese() ? L"未能拦截 LivePanoramaLocalSaveData 磁盘写入。继续在普通 Live "
                                    L"中强开全景机位，可能会覆盖你原本在官方全景 Live 中的本地机位存档。"
                                  : L"Failed to hook LivePanoramaLocalSaveData disk writes. "
                                    "Continuing forced Panorama in regular Lives may overwrite your official Panorama "
                                    "local camera bookmarks.",
                Lang::Text::Ok
            );
        }
    }
}

// Campus.Live.LiveSceneModel..ctor
void LiveSceneModel_ctor_Hook(void* self, bool isTutorialLive, void* liveFixedData, const MethodInfo* method) {
    RestorePatchedFixedData();
    ResetPanoramaLiveState();

    [&] {
        if (!Config::enabled || !Config::LivePanoramaEnabled || isTutorialLive || !liveFixedData) return;

        int32_t origLiveType = _offLiveType.Read<int32_t>(liveFixedData);
        if (origLiveType == kLiveTypePanorama) return;

        CheckLocalSaveProtection();

        patchedFixedData = liveFixedData;
        savedOrigLiveType = origLiveType;
        _offLiveType.Write<int32_t>(liveFixedData, kLiveTypePanorama);
        session.forcedPanorama = true;
        log_write<kLog>(L"[panorama] Forced LiveFixedData._LiveType {} -> 2 (Panorama)\n", origLiveType);
    }();

    LiveSceneModel_ctor_Orig(self, isTutorialLive, liveFixedData, method);

    // Suppress Nullable<TutorialType> (8 bytes: hasValue + value) so regular Lives never pop Panorama tutorial 34
    if (session.forcedPanorama) {
        _offPlayTutorialType.Write<uint64_t>(self, 0);
    }
}

// LocalSaveData<LivePanoramaLocalSaveData>.Save
void LocalSaveData_Save_Hook(void* self, void* label, const MethodInfo* method) {
    if (session.forcedPanorama && unity::IsInstanceOf(self, &_clsLivePanoramaSaveData)) {
        if (!session.suppressedDiskSaveLogged) {
            session.suppressedDiskSaveLogged = true;
            log_write<kLog>(
                L"[panorama] Suppressed LivePanoramaLocalSaveData disk Save (in-memory only, forcedPanorama=1)\n"
            );
        }
        return;
    }
    LocalSaveData_Save_Orig(self, label, method);
}

// Campus.Live.LivePanoramaCameraModel..ctor
void LivePanoramaModel_ctor_Hook(void* self, void* musicId, const MethodInfo* method) {
    LivePanoramaModel_ctor_Orig(self, musicId, method);
    if (session.forcedPanorama && _fnLocalSaveRemoveCache && _methodLocalSaveRemoveCache) {
        _fnLocalSaveRemoveCache(nullptr, _methodLocalSaveRemoveCache);
        log_write<kLog>(L"[panorama] Evicted LivePanoramaLocalSaveData cache (protects official disk save)\n");
    }
}

// Campus.Live.LiveScenePresenter.InitializeModel
void LiveScene_InitModel_Hook(void* self, const MethodInfo* method) {
    LiveScene_InitModel_Orig(self, method);
    if (!session.forcedPanorama) return;

    void* sceneModel = _offSceneModel.Ref(self);
    void* liveModel = _offLiveModel.Ref(self);
    if (!sceneModel || !liveModel) return;

    void* loadingParam = _offLiveLoadingParam.Ref(sceneModel);
    void* fixedData = _offFixedData.Ref(liveModel);

    // MV / non-TrueEnd Lives skip CreateLiveLoadingParam in InitializeModel, but PlayLiveSequenceAsync reads it
    if (!loadingParam && fixedData) {
        _fnCreateLiveLoadingParam(sceneModel, fixedData, liveModel, nullptr);
        loadingParam = _offLiveLoadingParam.Ref(sceneModel);
        log_write<kLog>(L"[panorama] Created missing LiveLoadingParam -> {:p}\n", loadingParam);
    }
}

// Campus.Live.Live3DPresenter.<>c.<SetTimelineObjectsAsync>b__(CampusCameraSwitcher)
bool Live3DC_SetTimelineCamPred_Hook(void* self, void* switcher, const MethodInfo* method) {
    bool res = Live3DC_SetTimelineCamPred_Orig(self, switcher, method);
    if (!res || !session.forcedPanorama) return res;

    // Mirror SetTimelineObjectsAsync's switcher teardown before hiding it from _cameraSwitcher
    int32_t count = _fnSwitcherGetCount(switcher, nullptr);
    for (int32_t i = 0; i < count; ++i) {
        void* cam = _fnSwitcherGetCam(switcher, i, nullptr);
        if (!cam) continue;
        if (void* director = _offSwitchableDirector.Ref(cam)) _fnDirectorStop(director, nullptr);
        if (void* vcam = _offSwitchableVcam.Ref(cam)) _offVcamPriority.Write<int32_t>(vcam, -100);
    }
    log_write<kLog>(
        L"[panorama] Disabled normal CampusCameraSwitcher={:p} (count={}) so HasCameraHolder is queried\n", switcher,
        count
    );
    return false;
}

// Campus.Common.Live.CampusLiveTimelineController.get_HasCameraHolder
bool TimelineCtrl_HasCamHolder_Hook(void* self, const MethodInfo* method) {
    bool orig = TimelineCtrl_HasCamHolder_Orig(self, method);
    if (!session.forcedPanorama || orig) return orig;
    EnsureSyntheticPanoramaRigs(self);
    return TimelineCtrl_HasCamHolder_Orig(self, method);
}

// Campus.Live.LivePanoramaCameraManager.LateUpdate
void PanoramaMgr_LateUpdate_Hook(void* self, const MethodInfo* method) {
    session.lastPanoramaManager = self;
    float dt = _fnTimeDeltaTime(nullptr);
    if (dt <= 0.0f) dt = 1.0f / 60.0f;
    if (session.forcedPanorama && Config::PanoramaFocusFollowActor &&
        session.lastSwitchedType == kPanoramaCameraTypeFocus) {
        UpdateFocusFollowOffsets(dt, false);
    }
    PanoramaMgr_LateUpdate_Orig(self, method);
    UpdateLiveDroneFlight(self, dt);
}

// Campus.Live.LivePanoramaCameraManager.OnFinalize
void PanoramaMgr_OnFinalize_Hook(void* self, const MethodInfo* method) {
    SetLiveDroneSessionActive(false);
    GlobalToast::Hide();
    PanoramaMgr_OnFinalize_Orig(self, method);
    RestorePatchedFixedData();
    ResetPanoramaLiveState();
}

struct DroneSwitchPlan {
    bool align = false;
    bool anchoredToIdol = false;
    Vector3 camPos{};
    Vector3 camEuler{};
    Vector3 idolPos{};
};

bool TrackPrevDroneSlotMovement() {
    if (session.lastSwitchedType != kPanoramaCameraTypeDrone || !unity::GetNativePtr(session.droneCam) ||
        session.lastDroneIndex < 0 || session.lastDroneIndex >= 4) {
        return false;
    }
    void* droneTr = unity::GetComponentTransform(session.droneCam);
    if (!unity::GetNativePtr(droneTr)) return false;

    Vector3 curDronePos{};
    _fnTransformGetPos(&curDronePos, droneTr, nullptr);
    if (DistSq(curDronePos, session.lastDroneSetPos) < (0.5f * 0.5f)) return false;

    Vector3 curIdolPos{};
    if (GetCurrentIdolAnchorPos(curIdolPos)) {
        session.droneSlots[session.lastDroneIndex].idolPos = curIdolPos;
    }
    return true;
}

DroneSwitchPlan PrepareDroneSwitch(int32_t index, bool isInitialSet, bool prevDroneMoved) {
    DroneSwitchPlan plan{};
    if (!isInitialSet && (session.lastSwitchedType == -1 || session.lastSwitchedType == kPanoramaCameraTypeFocus)) {
        session.lastOpenFront = GetIdolStageAnchor().front;
    }

    const auto& slot = session.droneSlots[index];
    if (!isInitialSet && slot.aligned && !IdolMovedFarFrom(slot.idolPos, 2.5f)) return plan;

    bool idolMovedWhileParked = !isInitialSet && session.lastSwitchedType == kPanoramaCameraTypeDrone &&
        !prevDroneMoved && IdolMovedFarFrom(session.lastDroneSetIdolPos, 2.5f);

    if (isInitialSet || idolMovedWhileParked) {
        ComputeDroneIdolAnchor(plan.camPos, plan.camEuler, isInitialSet, &plan.idolPos);
        plan.align = true;
        plan.anchoredToIdol = true;
    } else if (void* mainCam = _fnGetMainCamera(nullptr)) {
        if (void* mainTr = unity::GetComponentTransform(mainCam); unity::GetNativePtr(mainTr)) {
            _fnTransformGetPos(&plan.camPos, mainTr, nullptr);
            _fnTransformGetEuler(&plan.camEuler, mainTr, nullptr);
            plan.align = true;
        }
    }
    return plan;
}

void CommitDroneSwitch(int32_t index, DroneSwitchPlan& plan) {
    if (plan.align && unity::GetNativePtr(session.droneCam)) {
        _fnDroneSetTransform(session.droneCam, &plan.camPos, &plan.camEuler, nullptr);
        auto& slot = session.droneSlots[index];
        bool wasAligned = slot.aligned;
        slot.aligned = true;
        Vector3 idolPos = plan.idolPos;
        if (!plan.anchoredToIdol) GetCurrentIdolAnchorPos(idolPos);
        slot.idolPos = idolPos;
        session.lastDroneSetIdolPos = idolPos;
        session.lastDroneSetPos = plan.camPos;
        log_write<kLog>(
            L"[panorama] {} Drone slot {} to {} pos=({:.2f},{:.2f},{:.2f}) euler=({:.1f},{:.1f},{:.1f})\n",
            wasAligned ? L"Re-anchored" : L"Aligned", index, plan.anchoredToIdol ? L"idol" : L"MainCamera",
            plan.camPos.x, plan.camPos.y, plan.camPos.z, plan.camEuler.x, plan.camEuler.y, plan.camEuler.z
        );
    } else if (unity::GetNativePtr(session.droneCam)) {
        if (void* droneTr = unity::GetComponentTransform(session.droneCam); unity::GetNativePtr(droneTr)) {
            _fnTransformGetPos(&session.lastDroneSetPos, droneTr, nullptr);
        }
        session.lastDroneSetIdolPos = session.droneSlots[index].idolPos;
    }
    session.lastDroneIndex = index;
}

// Campus.Live.LiveScenePresenter.SwitchPanoramaCamera
void LiveScene_SwitchCam_Hook(void* self, int32_t type, int32_t index, bool isInitialSet, const MethodInfo* method) {
    const bool isValidDroneSlot = (type == kPanoramaCameraTypeDrone && index >= 0 && index < 4);
    DroneSwitchPlan dronePlan{};

    if (session.forcedPanorama) {
        bool prevDroneMoved = !isInitialSet && TrackPrevDroneSlotMovement();

        if (type == kPanoramaCameraTypeFocus) {
            if (isInitialSet || session.lastSwitchedType != kPanoramaCameraTypeFocus) {
                UpdateFocusFollowOffsets(0.0f, true);
            }
        } else if ((type == kPanoramaCameraTypeCrane || type == kPanoramaCameraTypeStage) && !isInitialSet) {
            bool farFromAnchor = (type == kPanoramaCameraTypeCrane)
                ? (!session.hasCraneAnchor || IdolMovedFarFrom(session.craneAnchorPos, 2.5f))
                : (!session.hasStageAnchor || [&] {
                      StageAnchor groupAnchor = GetStageGroupAnchor();
                      return groupAnchor.valid && DistSq(groupAnchor.pos, session.stageAnchorPos) > (2.5f * 2.5f);
                  }());
            if (session.lastSwitchedType != type || farFromAnchor) {
                bool fromOpenView =
                    (session.lastSwitchedType != kPanoramaCameraTypeCrane &&
                     session.lastSwitchedType != kPanoramaCameraTypeStage);
                RepositionCraneOrStageRigs(type, fromOpenView);
            }
        } else if (isValidDroneSlot) {
            dronePlan = PrepareDroneSwitch(index, isInitialSet, prevDroneMoved);
        }
    }

    session.userCamUpdatedInSwitch = false;
    LiveScene_SwitchCam_Orig(self, type, index, isInitialSet, method);

    const bool committed = session.userCamUpdatedInSwitch || isInitialSet;
    if (!committed) return;

    session.lastSwitchedType = type;
    if (type != kPanoramaCameraTypeDrone) {
        session.lastDroneIndex = -1;
        return;
    }
    if (session.forcedPanorama && isValidDroneSlot) {
        CommitDroneSwitch(index, dronePlan);
    }
    if (unity::GetNativePtr(session.lastPanoramaManager)) {
        if (void* drone = _offMgrDroneCamera.Ref(session.lastPanoramaManager); unity::GetNativePtr(drone)) {
            CaptureDroneInitialPose(drone, true);
        }
    }
}

// Campus.Common.Live.CampusLiveTimelineController.SetUserCamera
void TimelineCtrl_SetUserCam_Hook(void* self, void* camera, const MethodInfo* method) {
    session.userCamUpdatedInSwitch = true;
    TimelineCtrl_SetUserCam_Orig(self, camera, method);
}

} // namespace

// ==================== Public API ====================

bool TryReanchorDroneToIdol(Vector3& outPos, Vector3& outEuler) {
    auto* actor = CurrentActor();
    if (!session.forcedPanorama || !actor ||
        (!unity::GetNativePtr(actor->headTr) && !unity::GetNativePtr(actor->rootTr))) {
        return false;
    }
    Vector3 idolPos{};
    ComputeDroneIdolAnchor(outPos, outEuler, true, &idolPos);
    session.lastDroneSetPos = outPos;
    session.lastDroneSetIdolPos = idolPos;
    if (session.lastDroneIndex >= 0 && session.lastDroneIndex < 4) {
        session.droneSlots[session.lastDroneIndex] = {true, idolPos};
    }
    return true;
}

TargetActorInfo GetTargetActor() {
    TargetActorInfo info{};
    auto* entry = CurrentActor();
    if (!entry) return info;
    ResolveActorIdentity(*entry);
    info.index = session.targetActorIndex;
    info.total = static_cast<int32_t>(session.actors.size());
    info.actor = entry->actor;
    info.name = entry->name;
    info.rawId = entry->rawId;
    return info;
}

} // namespace Live::Panorama
