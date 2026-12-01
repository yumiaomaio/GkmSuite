/**
 * @file camera.cpp
 * @brief Free camera flight controller, DoF/FOV manipulation, and telemetry for Photography mode.
 *
 * Key Mechanisms:
 * - Camera Rig Separation: Splits control between parent ground capsule (`PhotographyActivityMoveController`,
 * XZ/gravity) and child camera (`PhotographyActivityCameraController`, Y elevation + pitch/yaw/roll rotations).
 * - 6-DOF Free Flight & Noclip: Intercepts translation and rotation updates; bypasses CharacterController collision
 *   and Cinemachine constraints when noclip is enabled.
 * - Native Pose Recovery: Reads `PhotographyActivityControllerModel.<StartData>k__BackingField` to accurately
 *   restore initial camera position, height, and orientation on reset.
 * - Telemetry Bridge: Feeds optical parameters (FOV, focal length, Euler angles, coordinates) to external UI host.
 */

#include "features/photography/camera.hpp"
#include "features/camera/flight_input.hpp"
#include "core/hook_registry.hpp"
#include "core/config/main.hpp"
#include "core/config/camera.hpp"
#include "core/util/log.hpp"
#include "il2cpp/unity/transform.hpp"
#include "il2cpp/unity/types.hpp"

#include <windows.h>
#include <algorithm>
#include <atomic>
#include <cmath>

using unity::Vector2;
using unity::Vector3;

namespace Photography {
namespace {

// ==================== Constants & Types ====================
constexpr bool kLog = true;

// Memory layout of PhotographyActivityControllerModel._StartData_k__BackingField (ValueTuple)
struct PhotographyStartData {
    Vector3 position; // +0x00: initial capsule position in world coordinates (X, Y, Z)
    float angleX; // +0x0C: initial camera pitch (deg)
    float angleY; // +0x10: initial camera yaw (deg)
    float colliderY; // +0x14: ground collider baseline offset
    float cameraHeight; // +0x18: initial camera absolute height (m)
};

struct InitialPoseState {
    void* lastSelf = nullptr;
    float localHeight = 1.2f;
    bool recordedHeight = false;
    float yaw = -180.0f;
    bool recordedYaw = false;
    Vector3 scenePos{};
    bool recordedPos = false;
};

// ==================== IL2CPP Metadata Reflection ====================
using TransformGetPosition_t = Vector3* (*)(Vector3* retstr, void* self, const MethodInfo* method);
using TransformGetEulerAngles_t = Vector3* (*)(Vector3* retstr, void* self, const MethodInfo* method);
using TransformSetPosition_t = void (*)(void* self, Vector3* value, const MethodInfo* method);
using TransformGetLocalPosition_t = Vector3* (*)(Vector3* retstr, void* self, const MethodInfo* method);
using TransformSetLocalPosition_t = void (*)(void* self, Vector3* value, const MethodInfo* method);
using TransformSetLocalEulerAngles_t = void (*)(void* self, Vector3* value, const MethodInfo* method);
using BehaviourSetEnabled_t = void (*)(void* self, bool value, const MethodInfo* method);

il2cpp::AutoMethod<TransformGetPosition_t> _fnGetPosition{&unity::classes::Transform, "get_position", 0};
il2cpp::AutoMethod<TransformGetEulerAngles_t> _fnGetEulerAngles{&unity::classes::Transform, "get_eulerAngles", 0};
il2cpp::AutoMethod<TransformSetPosition_t> _fnSetPosition{&unity::classes::Transform, "set_position", 1};
il2cpp::AutoMethod<TransformGetLocalPosition_t> _fnGetLocalPosition{&unity::classes::Transform, "get_localPosition", 0};
il2cpp::AutoMethod<TransformSetLocalPosition_t> _fnSetLocalPosition{&unity::classes::Transform, "set_localPosition", 1};
il2cpp::AutoMethod<TransformSetLocalEulerAngles_t> _fnSetLocalEulerAngles{
    &unity::classes::Transform, "set_localEulerAngles", 1
};
il2cpp::AutoMethod<BehaviourSetEnabled_t> _fnBehaviourSetEnabled{&unity::classes::Behaviour, "set_enabled", 1};

using CameraGetMain_t = void* (*)(const MethodInfo* method);
using CameraGetFieldOfView_t = float (*)(void* self, const MethodInfo* method);
using CameraGetFocalLength_t = float (*)(void* self, const MethodInfo* method);
using CameraSetFieldOfView_t = void (*)(void* self, float value, const MethodInfo* method);
using CameraSetFocalLength_t = void (*)(void* self, float value, const MethodInfo* method);

il2cpp::AutoMethod<CameraGetMain_t> _fnGetMainCamera{&unity::classes::Camera, "get_main", 0};
il2cpp::AutoMethod<CameraGetFieldOfView_t> _fnGetCameraFov{&unity::classes::Camera, "get_fieldOfView", 0};
il2cpp::AutoMethod<CameraGetFocalLength_t> _fnGetCameraFocalLength{&unity::classes::Camera, "get_focalLength", 0};
il2cpp::AutoMethod<CameraSetFieldOfView_t> _fnSetCameraFov{&unity::classes::Camera, "set_fieldOfView", 1};
il2cpp::AutoMethod<CameraSetFocalLength_t> _fnSetCameraFocalLength{&unity::classes::Camera, "set_focalLength", 1};

using AddCameraPosition_t = void (*)(void* self, float diffDelta, const MethodInfo* method);
using AddPosition_t = void (*)(void* self, Vector2 diffPosition, const MethodInfo* method);
using AddAngle_t = void (*)(void* self, Vector2 diffAngle, const MethodInfo* method);
using SetAngleZ_t = void (*)(void* self, float angleZ, const MethodInfo* method);
using SetZoomRatio_t = void (*)(void* self, float ratio, const MethodInfo* method);
using PhotographyReset_t = void (*)(void* self, const MethodInfo* method);
using MoveControllerSetPosition_t = void (*)(void* self, const Vector3* pos, float colliderY, const MethodInfo* method);

il2cpp::AutoClass _clsPhotoActCtrl{"PhotographyActivityController", "Campus.Photography", "campus-submodule.Runtime"};
il2cpp::AutoClass _clsPhotoCamCtrl{
    "PhotographyActivityCameraController", "Campus.Photography", "campus-submodule.Runtime"
};
il2cpp::AutoClass _clsPhotoMoveCtrl{
    "PhotographyActivityMoveController", "Campus.Photography", "campus-submodule.Runtime"
};
il2cpp::AutoClass _clsPhotoModel{
    "PhotographyActivityControllerModel", "Campus.Photography", "campus-submodule.Runtime"
};
il2cpp::AutoClass _clsPhotoContent{"PhotographyPhotoContentPresenter", "Campus.Photography", "Assembly-CSharp"};
il2cpp::AutoClass _clsPhotoScene{"PhotographyScenePresenter", "Campus.Photography", "Assembly-CSharp"};

il2cpp::AutoField _offCameraController{&_clsPhotoActCtrl, "_cameraController"};
il2cpp::AutoField _offMoveController{&_clsPhotoActCtrl, "_moveController"};
il2cpp::AutoField _offModel{&_clsPhotoActCtrl, "_model"};
il2cpp::AutoField _offVirtualCamera{&_clsPhotoCamCtrl, "_virtualCamera"};
il2cpp::AutoField _offBlockingCinemachine{&_clsPhotoCamCtrl, "_blockingCinemachine"};
il2cpp::AutoField _offCameraTransform{&_clsPhotoCamCtrl, "_cameraTransform"};
il2cpp::AutoField _offAddRotation{&_clsPhotoCamCtrl, "_addRotation"};
il2cpp::AutoField _offMaxLocalHeight{&_clsPhotoCamCtrl, "_maxLocalHeight"};
il2cpp::AutoField _offMinLocalHeight{&_clsPhotoCamCtrl, "_minLocalHeight"};
il2cpp::AutoField _offCollider{&_clsPhotoMoveCtrl, "_collider"};
il2cpp::AutoField _offStartData{&_clsPhotoModel, "<StartData>k__BackingField"};

il2cpp::AutoMethod<AddCameraPosition_t> _fnAddCameraPosition{&_clsPhotoActCtrl, "AddCameraPosition", 1};
il2cpp::AutoMethod<AddPosition_t> _fnAddPosition{&_clsPhotoActCtrl, "AddPosition", 1};
il2cpp::AutoMethod<AddAngle_t> _fnAddAngle{&_clsPhotoActCtrl, "AddAngle", 1};
il2cpp::AutoMethod<SetAngleZ_t> _fnSetAngleZ{&_clsPhotoCamCtrl, "SetAngleZ", 1};
il2cpp::AutoMethod<SetZoomRatio_t> _fnSetZoomRatio{&_clsPhotoActCtrl, "SetZoomRatio", 1};
il2cpp::AutoMethod<PhotographyReset_t> _fnPhotographyReset{&_clsPhotoActCtrl, "Reset", 0};
il2cpp::AutoMethod<MoveControllerSetPosition_t> _fnMoveControllerSetPosition{&_clsPhotoMoveCtrl, "SetPosition", 2};

// ==================== Internal State ====================
bool noclipEnabled = false;
float currentTiltAngle = 0.0f;
float speedMultiplier = 1.0f;
float horizontalSpeedScale = 1.0f;
float verticalSpeedScale = 1.0f;
float rotationSpeedScale = 1.0f;
float tiltSpeedScale = 1.0f;
float sprintMultiplier = 3.5f;
bool tiltNeedsApply = false;
float currentFocalLength = 45.0f;
bool focalInitialized = false;
InitialPoseState initialPose;

std::atomic pendingResetPitch{false};
std::atomic pendingResetYaw{false};
std::atomic pendingResetHeight{false};
std::atomic pendingResetRoll{false};
std::atomic pendingResetFocal{false};
std::atomic pendingResetPosX{false};
std::atomic pendingResetPosZ{false};
std::atomic pendingResetAll{false};

// ==================== Hook Declarations & Orig ====================
void PhotoActivity_LateUpdate_Hook(void* self, const MethodInfo* method);
decltype(&PhotoActivity_LateUpdate_Hook) PhotoActivity_LateUpdate_Orig = nullptr;

void PhotoMove_MoveCollider_Hook(void* self, float x, float z, const MethodInfo* method);
decltype(&PhotoMove_MoveCollider_Hook) PhotoMove_MoveCollider_Orig = nullptr;

void PhotoContent_SetActive_Hook(void* self, bool isActive, const MethodInfo* method);
decltype(&PhotoContent_SetActive_Hook) PhotoContent_SetActive_Orig = nullptr;

void PhotoScene_OnFinalize_Hook(void* self, const MethodInfo* method);
decltype(&PhotoScene_OnFinalize_Hook) PhotoScene_OnFinalize_Orig = nullptr;

void PhotoContent_AddZoom_Hook(void* self, float zoomRatio, const MethodInfo* method);
decltype(&PhotoContent_AddZoom_Hook) PhotoContent_AddZoom_Orig = nullptr;

void PhotoContent_SetZoom_Hook(void* self, float zoomRatio, const MethodInfo* method);
decltype(&PhotoContent_SetZoom_Hook) PhotoContent_SetZoom_Orig = nullptr;

// ==================== Auto Registration ====================
AutoHookMethod _regPhotoLateUpdate{
    &_clsPhotoActCtrl, "LateUpdate", 0, PhotoActivity_LateUpdate_Hook, &PhotoActivity_LateUpdate_Orig
};

AutoHookMethod _regPhotoMoveCollider{
    &_clsPhotoMoveCtrl,
    "MoveCollider",
    {"System.Single", "System.Single"},
    PhotoMove_MoveCollider_Hook,
    &PhotoMove_MoveCollider_Orig
};

AutoHookMethod _regPhotoContentSetActive{
    &_clsPhotoContent, "SetActive", {"System.Boolean"}, PhotoContent_SetActive_Hook, &PhotoContent_SetActive_Orig
};

AutoHookMethod _regPhotoSceneOnFinalize{
    &_clsPhotoScene, "OnFinalize", 0, PhotoScene_OnFinalize_Hook, &PhotoScene_OnFinalize_Orig
};

AutoHookMethod _regAddZoomCamera{
    &_clsPhotoContent, "AddZoomCamera", 1, PhotoContent_AddZoom_Hook, &PhotoContent_AddZoom_Orig
};

AutoHookMethod _regSetZoomCamera{
    &_clsPhotoContent, "SetZoomCamera", 1, PhotoContent_SetZoom_Hook, &PhotoContent_SetZoom_Orig
};

// ==================== Implementation & Slices ====================

// -------------------- Height & Blocking Limits --------------------

void UpdateHeightAndBlockingLimits(void* cameraController) {
    if (!cameraController) return;

    _offMaxLocalHeight.Write<float>(cameraController, 25.0f);
    _offMinLocalHeight.Write<float>(cameraController, noclipEnabled ? -10.0f : 0.05f);

    if (void* blockingCine = _offBlockingCinemachine.Ref(cameraController)) {
        _fnBehaviourSetEnabled(blockingCine, !noclipEnabled, nullptr);
    }
}

// -------------------- Flight Motion --------------------

void ApplyFocalLengthAdjustment(void* self, float focalDelta) {
    if (focalDelta == 0.0f) return;

    void* mainCam = _fnGetMainCamera(nullptr);
    if (!focalInitialized && mainCam) {
        float focal = _fnGetCameraFocalLength(mainCam, nullptr);
        if (focal <= 0.01f) {
            focal = CameraInput::FovToFocalLength(_fnGetCameraFov(mainCam, nullptr));
        }
        if (focal >= 10.0f && focal <= 300.0f) {
            currentFocalLength = focal;
            focalInitialized = true;
        }
    }

    currentFocalLength = std::clamp(currentFocalLength + focalDelta, 14.0f, 210.0f);
    focalInitialized = true;

    if (mainCam) {
        const float fov = CameraInput::FocalLengthToFov(currentFocalLength);
        _fnSetCameraFocalLength(mainCam, currentFocalLength, nullptr);
        _fnSetCameraFov(mainCam, fov, nullptr);
    }

    if (self) {
        const float ratio = (currentFocalLength - 18.0f) / (210.0f - 18.0f);
        _fnSetZoomRatio(self, std::clamp(ratio, 0.0f, 1.0f), nullptr);
    }
}

void ApplyFlightMotion(void* self, void* cameraController, const CameraInput::FlightInput& input) {
    if (input.moveX != 0.0f || input.moveZ != 0.0f) {
        _fnAddPosition(self, Vector2{input.moveX, input.moveZ}, nullptr);
    }

    if (input.yawDelta != 0.0f || input.pitchDelta != 0.0f) {
        _fnAddAngle(self, Vector2{input.yawDelta, input.pitchDelta}, nullptr);
    }

    if (input.heightDelta != 0.0f) {
        _fnAddCameraPosition(self, input.heightDelta, nullptr);
    }

    if (input.rollDelta != 0.0f) {
        currentTiltAngle += input.rollDelta;
        tiltNeedsApply = true;
    }
    if (input.resetRoll) {
        currentTiltAngle = 0.0f;
        tiltNeedsApply = true;
    }
    if (tiltNeedsApply && cameraController) {
        tiltNeedsApply = false;
        currentTiltAngle = std::clamp(currentTiltAngle, -85.0f, 85.0f);
        _fnSetAngleZ(cameraController, currentTiltAngle, nullptr);
    }

    ApplyFocalLengthAdjustment(self, input.focalDelta);
}

// -------------------- Pose Reset Operations --------------------

void RecordInitialPose(void* self, void* camTransform, void* virtualCamera, const PhotographyStartData* startData) {
    if (startData && startData->cameraHeight > 0.01f) {
        initialPose.yaw = startData->angleY;
        initialPose.recordedYaw = true;
        initialPose.scenePos = startData->position;
        initialPose.recordedPos = true;
    }

    if (!initialPose.recordedPos) {
        void* moveCtrl = _offMoveController.Ref(self);
        void* collider = _offCollider.Ref(moveCtrl);
        if (void* colTrans = unity::GetComponentTransform(collider)) {
            _fnGetPosition(&initialPose.scenePos, colTrans, nullptr);
            if (initialPose.scenePos.x != 0.0f || initialPose.scenePos.z != 0.0f) {
                initialPose.recordedPos = true;
                log_write<kLog>(
                    L"[photo-cam] Recorded initial scene pos: ({:.3f}, {:.3f}, {:.3f})\n", initialPose.scenePos.x,
                    initialPose.scenePos.y, initialPose.scenePos.z
                );
            }
        }
    }

    if (!initialPose.recordedHeight && virtualCamera) {
        if (void* vcamTrans = unity::GetComponentTransform(virtualCamera)) {
            Vector3 curPos{};
            _fnGetLocalPosition(&curPos, vcamTrans, nullptr);
            if (curPos.y != 0.0f) {
                initialPose.localHeight = curPos.y;
                initialPose.recordedHeight = true;
            }
        }
    }

    if (!initialPose.recordedYaw && camTransform) {
        Vector3 curEuler{};
        _fnGetEulerAngles(&curEuler, camTransform, nullptr);
        initialPose.yaw = curEuler.y;
        initialPose.recordedYaw = true;
        log_write<kLog>(L"[photo-cam] Recorded initial scene yaw: {:.1f}°\n", initialPose.yaw);
    }
}

void ResetRoll(void* cameraController, void* camTransform) {
    currentTiltAngle = 0.0f;
    tiltNeedsApply = true;
    _fnSetAngleZ(cameraController, 0.0f, nullptr);
    if (camTransform) {
        Vector3 euler{};
        _fnGetEulerAngles(&euler, camTransform, nullptr);
        euler.z = 0.0f;
        _fnSetLocalEulerAngles(camTransform, &euler, nullptr);
    }
    log_write<kLog>(L"[photo-cam] Reset Roll to 0.0°\n");
}

void ResetPitch(void* cameraController, void* camTransform, const PhotographyStartData* startData) {
    const float targetPitch = (startData && startData->cameraHeight > 0.01f) ? startData->angleX : 0.0f;
    if (camTransform) {
        Vector3 euler{};
        _fnGetEulerAngles(&euler, camTransform, nullptr);
        euler.x = targetPitch;
        _fnSetLocalEulerAngles(camTransform, &euler, nullptr);
    }
    if (Vector3* addRot = _offAddRotation.Ptr<Vector3>(cameraController)) {
        addRot->x = 0.0f;
    }
    log_write<kLog>(L"[photo-cam] Reset Pitch to default: {:.1f}°\n", targetPitch);
}

void ResetYaw(void* cameraController, void* camTransform, const PhotographyStartData* startData) {
    const float targetYaw = (startData && startData->cameraHeight > 0.01f) ? startData->angleY : initialPose.yaw;
    if (camTransform) {
        Vector3 euler{};
        _fnGetEulerAngles(&euler, camTransform, nullptr);
        euler.y = targetYaw;
        _fnSetLocalEulerAngles(camTransform, &euler, nullptr);
    }
    if (Vector3* addRot = _offAddRotation.Ptr<Vector3>(cameraController)) {
        addRot->y = 0.0f;
    }
    log_write<kLog>(L"[photo-cam] Reset Yaw to default: {:.1f}°\n", targetYaw);
}

void ResetHeight(void* self, void* virtualCamera, const PhotographyStartData* startData) {
    if (!virtualCamera) return;
    void* vcamTrans = unity::GetComponentTransform(virtualCamera);
    if (!vcamTrans) return;

    Vector3 curPos{};
    _fnGetLocalPosition(&curPos, vcamTrans, nullptr);

    float targetHeight = initialPose.localHeight;
    if (startData && startData->cameraHeight > 0.01f) {
        void* moveCtrl = _offMoveController.Ref(self);
        if (void* mcTrans = unity::GetComponentTransform(moveCtrl)) {
            Vector3 groundPos{};
            _fnGetPosition(&groundPos, mcTrans, nullptr);
            targetHeight = startData->cameraHeight - groundPos.y;
        }
    }
    curPos.y = targetHeight;
    _fnSetLocalPosition(vcamTrans, &curPos, nullptr);
    log_write<kLog>(L"[photo-cam] Reset Height to {:.2f}m\n", targetHeight);
}

void ResetFocalLength(void* self) {
    currentFocalLength = 45.0f;
    focalInitialized = true;
    if (void* mainCam = _fnGetMainCamera(nullptr)) {
        _fnSetCameraFocalLength(mainCam, 45.0f, nullptr);
        _fnSetCameraFov(mainCam, 29.86f, nullptr);
    }
    if (self) {
        constexpr float ratio = (45.0f - 18.0f) / (210.0f - 18.0f);
        _fnSetZoomRatio(self, std::clamp(ratio, 0.0f, 1.0f), nullptr);
    }
    log_write<kLog>(L"[photo-cam] Reset Focal Length to 45.0mm (FOV ~29.9°)\n");
}

void ResetHorizontalPosition(void* self, bool resetX, bool resetZ) {
    void* moveCtrl = _offMoveController.Ref(self);
    void* collider = _offCollider.Ref(moveCtrl);
    void* colTrans = unity::GetComponentTransform(collider);
    if (!colTrans) return;

    Vector3 curColPos{};
    _fnGetPosition(&curColPos, colTrans, nullptr);

    const float defaultX = initialPose.recordedPos ? initialPose.scenePos.x : curColPos.x;
    const float defaultZ = initialPose.recordedPos ? initialPose.scenePos.z : curColPos.z;
    const float targetX = resetX ? defaultX : curColPos.x;
    const float targetZ = resetZ ? defaultZ : curColPos.z;

    Vector3 targetPos{targetX, curColPos.y, targetZ};
    if (moveCtrl) {
        _fnMoveControllerSetPosition(moveCtrl, &targetPos, curColPos.y, nullptr);
    } else {
        _fnSetPosition(colTrans, &targetPos, nullptr);
    }
    log_write<kLog>(L"[photo-cam] Reset Horizontal Pos: X={:.3f}, Z={:.3f}\n", targetX, targetZ);
}

void ExecutePoseResets(void* self, void* cameraController) {
    if (!cameraController) return;

    void* camTransform = _offCameraTransform.Ref(cameraController);
    void* virtualCamera = _offVirtualCamera.Ref(cameraController);
    const auto* startData = _offStartData.Ptr<PhotographyStartData>(_offModel.Ref(self));

    if (initialPose.lastSelf != self) {
        initialPose.lastSelf = self;
        initialPose.recordedHeight = false;
        initialPose.recordedYaw = false;
        initialPose.recordedPos = false;
        focalInitialized = false;
    }

    RecordInitialPose(self, camTransform, virtualCamera, startData);

    if (pendingResetAll.exchange(false)) {
        _fnPhotographyReset(self, nullptr);
        currentTiltAngle = 0.0f;
        tiltNeedsApply = false;
        currentFocalLength = 45.0f;
        focalInitialized = true;
        log_write<kLog>(L"[photo-cam] Native scene entrance Reset executed\n");
    }

    if (pendingResetRoll.exchange(false) || (GetAsyncKeyState(VK_BACK) & 0x8000) ||
        (GetAsyncKeyState(VK_NUMPAD0) & 0x8000)) {
        ResetRoll(cameraController, camTransform);
    }

    if (pendingResetPitch.exchange(false)) {
        ResetPitch(cameraController, camTransform, startData);
    }

    if (pendingResetYaw.exchange(false)) {
        ResetYaw(cameraController, camTransform, startData);
    }

    if (pendingResetHeight.exchange(false)) {
        ResetHeight(self, virtualCamera, startData);
    }

    if (pendingResetFocal.exchange(false)) {
        ResetFocalLength(self);
    }

    const bool doResetX = pendingResetPosX.exchange(false);
    const bool doResetZ = pendingResetPosZ.exchange(false);
    if (doResetX || doResetZ) {
        ResetHorizontalPosition(self, doResetX, doResetZ);
    }
}

// -------------------- Telemetry Reporting --------------------

void PublishTelemetry(void* cameraController) {
    if (!cameraController) return;

    static ULONGLONG lastTelemetryTime = 0;
    const ULONGLONG now = GetTickCount64();
    if (now - lastTelemetryTime < 100) return;
    lastTelemetryTime = now;

    void* camTransform = _offCameraTransform.Ref(cameraController);
    if (!camTransform) return;

    Vector3 worldPos{}, eulerAngles{};
    _fnGetPosition(&worldPos, camTransform, nullptr);
    _fnGetEulerAngles(&eulerAngles, camTransform, nullptr);

    const float realVelocity = 1.0f * horizontalSpeedScale;

    float focalLength = 0.0f;
    float fov = 0.0f;
    if (void* mainCam = _fnGetMainCamera(nullptr)) {
        focalLength = _fnGetCameraFocalLength(mainCam, nullptr);
        fov = _fnGetCameraFov(mainCam, nullptr);
    }
    if (focalLength <= 0.01f && fov > 0.01f) {
        focalLength = CameraInput::FovToFocalLength(fov);
    }

    CameraHost::TelemetrySnapshot snap{};
    snap.posX = worldPos.x;
    snap.posY = worldPos.y;
    snap.posZ = worldPos.z;
    snap.pitch = CameraInput::NormalizeAngle180(eulerAngles.x);
    snap.yaw = CameraInput::NormalizeAngle180(eulerAngles.y);
    snap.roll = CameraInput::NormalizeAngle180(eulerAngles.z);
    snap.tiltAngle = currentTiltAngle;
    snap.masterSpeed = horizontalSpeedScale;
    snap.horizontalScale = horizontalSpeedScale;
    snap.verticalScale = verticalSpeedScale;
    snap.rotationScale = rotationSpeedScale;
    snap.tiltScale = tiltSpeedScale;
    snap.sprintMultiplier = 1.0f;
    snap.currentSpeedMps = realVelocity;
    snap.currentSpeedKmh = realVelocity * 3.6f;
    snap.isSprint = false;
    snap.noclipEnabled = noclipEnabled;
    snap.inPhotography = true;
    snap.focalLength = (focalInitialized && currentFocalLength > 0.1f) ? currentFocalLength : focalLength;
    snap.fov = fov;
    CameraHost::PushTelemetry(snap);
}

// -------------------- Controller LateUpdate Hook --------------------
// Campus.Photography.PhotographyActivityController.LateUpdate
void PhotoActivity_LateUpdate_Hook(void* self, const MethodInfo* method) {
    if (!self) {
        PhotoActivity_LateUpdate_Orig(self, method);
        return;
    }

    // Only process camera flight controls and telemetry when in active photography mode (not in setting/costume screen)
    if (!CameraInput::IsModeActive(CameraInput::Mode::Photography)) {
        PhotoActivity_LateUpdate_Orig(self, method);
        return;
    }

    const float rotateStep = 7.5f * rotationSpeedScale;
    const float tiltStep = 0.5f * tiltSpeedScale;
    const float yStep = 20.0f * verticalSpeedScale;
    constexpr float focalStep = 0.5f;

    const CameraInput::FlightInput input = CameraInput::PollFlightInput(rotateStep, tiltStep, yStep, focalStep);

    if (input.togglePanel) {
        CameraHost::Toggle();
    }
    if (input.toggleNoclip) {
        noclipEnabled = !noclipEnabled;
        log_write<kLog>(
            L"[photo-cam] Noclip Mode toggled: {}\n", noclipEnabled ? L"ON (No-Collision)" : L"OFF (Standard Collision)"
        );
    }

    void* cameraController = _offCameraController.Ref(self);
    UpdateHeightAndBlockingLimits(cameraController);
    ApplyFlightMotion(self, cameraController, input);

    PhotoActivity_LateUpdate_Orig(self, method);

    ExecutePoseResets(self, cameraController);
    PublishTelemetry(cameraController);
}

// -------------------- MoveCollider Hook --------------------
// Campus.Photography.PhotographyActivityMoveController.MoveCollider
void PhotoMove_MoveCollider_Hook(void* self, float x, float z, const MethodInfo* method) {
    // Native base speed is 4.0 m/s; 0.25f scales 1.00x baseline to exactly 1.0 m/s
    const float finalScale = 0.25f * horizontalSpeedScale;

    x *= finalScale;
    z *= finalScale;

    if (noclipEnabled) {
        void* collider = _offCollider.Ref(self);
        if (void* transform = unity::GetComponentTransform(collider)) {
            Vector3 pos{};
            _fnGetPosition(&pos, transform, nullptr);
            pos.x += x;
            pos.z += z;
            _fnSetPosition(transform, &pos, nullptr);
            return;
        }
    }
    PhotoMove_MoveCollider_Orig(self, x, z, method);
}

// -------------------- Scene Lifecycle & Zoom Interception Hooks --------------------
// Campus.Photography.PhotographyPhotoContentPresenter.SetActive
void PhotoContent_SetActive_Hook(void* self, bool isActive, const MethodInfo* method) {
    log_write<kLog>(L"[photo-cam] PhotographyPhotoContentPresenter.SetActive: {}\n", isActive);

    CameraInput::SetModeActive(CameraInput::Mode::Photography, isActive);

    if (isActive) {
        CameraHost::ActivateBackend("photography");
        if (Config::PhotographyCameraAutoOpen) {
            CameraHost::Open();
        }
    } else {
        CameraHost::DeactivateBackend("photography");
        CameraHost::Close();
    }

    PhotoContent_SetActive_Orig(self, isActive, method);
}

// Campus.Photography.PhotographyScenePresenter.OnFinalize
void PhotoScene_OnFinalize_Hook(void* self, const MethodInfo* method) {
    log_write<kLog>(L"[photo-cam] PhotographyScenePresenter.OnFinalize\n");
    CameraInput::SetModeActive(CameraInput::Mode::Photography, false);
    CameraHost::DeactivateBackend("photography");
    CameraHost::Close();
    PhotoScene_OnFinalize_Orig(self, method);
}

// Campus.Photography.PhotographyPhotoContentPresenter.AddZoomCamera
void PhotoContent_AddZoom_Hook(void* self, float zoomRatio, const MethodInfo* method) {
    if ((GetAsyncKeyState('W') & 0x8000) || (GetAsyncKeyState('S') & 0x8000)) {
        return;
    }
    PhotoContent_AddZoom_Orig(self, zoomRatio, method);
}

// Campus.Photography.PhotographyPhotoContentPresenter.SetZoomCamera
void PhotoContent_SetZoom_Hook(void* self, float zoomRatio, const MethodInfo* method) {
    if ((GetAsyncKeyState('W') & 0x8000) || (GetAsyncKeyState('S') & 0x8000)) {
        return;
    }
    PhotoContent_SetZoom_Orig(self, zoomRatio, method);
}

AutoInit _initCameraConfig{[] {
    Config::camera.Load();
    horizontalSpeedScale = Config::camera.horizontalScale.value;
    verticalSpeedScale = Config::camera.verticalScale.value;
    rotationSpeedScale = Config::camera.rotationScale.value;
    tiltSpeedScale = Config::camera.tiltScale.value;
    CameraHost::RegisterBackend(
        "photography",
        {
            .applyCommand = ApplyControlCommand,
            .populateInitialTelemetry = PopulateInitialTelemetry,
            .saveSpeedConfig = SaveSpeedConfig,
            .resetSpeedConfig = ResetSpeedConfig,
        },
        true
    );
}};

} // namespace

// ==================== Public API ====================

void ApplyControlCommand(const CameraHost::ControlCommand& cmd) {
    speedMultiplier = std::clamp(cmd.masterSpeed, 0.05f, 10.00f);
    horizontalSpeedScale = std::clamp(cmd.horizontalScale, 0.10f, 50.00f);
    verticalSpeedScale = std::clamp(cmd.verticalScale, 0.10f, 50.00f);
    rotationSpeedScale = std::clamp(cmd.rotationScale, 0.10f, 5.00f);
    tiltSpeedScale = std::clamp(cmd.tiltScale, 0.10f, 5.00f);
    sprintMultiplier = std::clamp(cmd.sprintMultiplier, 1.50f, 8.00f);
    float clampedTilt = std::clamp(cmd.tiltAngle, -85.0f, 85.0f);
    if (std::abs(currentTiltAngle - clampedTilt) > 0.01f) {
        currentTiltAngle = clampedTilt;
        tiltNeedsApply = true;
    }
    noclipEnabled = cmd.noclipEnabled;
    if (cmd.resetPitch) pendingResetPitch = true;
    if (cmd.resetYaw) pendingResetYaw = true;
    if (cmd.resetHeight) pendingResetHeight = true;
    if (cmd.resetRoll) pendingResetRoll = true;
    if (cmd.resetFocal) pendingResetFocal = true;
    if (cmd.resetPosX) pendingResetPosX = true;
    if (cmd.resetPosZ) pendingResetPosZ = true;
}

void PopulateInitialTelemetry(CameraHost::TelemetrySnapshot& snap) {
    snap.masterSpeed = speedMultiplier;
    snap.horizontalScale = horizontalSpeedScale;
    snap.verticalScale = verticalSpeedScale;
    snap.rotationScale = rotationSpeedScale;
    snap.tiltScale = tiltSpeedScale;
    snap.sprintMultiplier = sprintMultiplier;
    snap.tiltAngle = currentTiltAngle;
    snap.noclipEnabled = noclipEnabled;
    const float realVelocity = 1.0f * horizontalSpeedScale;
    snap.currentSpeedMps = realVelocity;
    snap.currentSpeedKmh = realVelocity * 3.6f;
    snap.inPhotography = true;
}

void SaveSpeedConfig() {
    Config::camera.horizontalScale = horizontalSpeedScale;
    Config::camera.verticalScale = verticalSpeedScale;
    Config::camera.rotationScale = rotationSpeedScale;
    Config::camera.tiltScale = tiltSpeedScale;
    Config::camera.Save();
    log_write<kLog>(
        L"[photo-cam] Camera speed config saved to camera_config.json: H={:.2f}, V={:.2f}, R={:.2f}, T={:.2f}\n",
        horizontalSpeedScale, verticalSpeedScale, rotationSpeedScale, tiltSpeedScale
    );
}

void ResetSpeedConfig() {
    Config::camera.Reset();
    horizontalSpeedScale = Config::camera.horizontalScale.value;
    verticalSpeedScale = Config::camera.verticalScale.value;
    rotationSpeedScale = Config::camera.rotationScale.value;
    tiltSpeedScale = Config::camera.tiltScale.value;
    log_write<kLog>(L"[photo-cam] Camera speed config reset to defaults\n");
}

} // namespace Photography
