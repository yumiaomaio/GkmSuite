/**
 * @file drone_controller.cpp
 * @brief 6-DOF Live Drone flight controller, bounds/collider unlocking, and CameraHost backend.
 *
 * Key Mechanisms:
 * - Unified Flight Input & UI Bridge: Consumes CameraInput::PollFlightInput and registers the
 *   "live_drone" backend on CameraHost so Photography and Live Drone share HUD/controls.
 * - Unbounded Free Flight: Automatically disables Drone SphereCollider and unlocks _minY/_maxY
 *   while active, restoring original prefab bounds when switching out of Drone or finalizing Live.
 * - HUD Reset Re-Anchoring: Clicking any reset on the bottom HUD capsule in forced Panorama Live
 *   re-anchors Drone in front of the current target idol (TryReanchorDroneToIdol).
 */

#include "features/live_panorama/internal.hpp"
#include "features/camera/flight_input.hpp"
#include "core/config/camera.hpp"
#include "core/config/main.hpp"
#include "core/util/log.hpp"
#include "il2cpp/unity/object.hpp"
#include "il2cpp/unity/transform.hpp"
#include "view/camera/host.hpp"

#include <windows.h>
#include <algorithm>
#include <cmath>
#include <utility>

namespace Live::Panorama {

using unity::Vector3;
namespace {

// ==================== Constants & Types ====================
constexpr float kDroneBaseMoveSpeed = 2.5f; // m/s at 1.00x
constexpr float kDroneBaseVertSpeed = 2.0f; // m/s at 1.00x
constexpr float kDroneBaseRotSpeed = 75.0f; // deg/s at 1.00x
constexpr float kDroneBaseTiltSpeed = 45.0f; // deg/s at 1.00x
constexpr float kDroneBaseFocalSpeed = 30.0f; // mm/s at 1.00x

struct PendingResets {
    bool pitch = false;
    bool yaw = false;
    bool height = false;
    bool roll = false;
    bool focal = false;
    bool posX = false;
    bool posZ = false;

    bool AnyPose() const { return posX || posZ || height || pitch || yaw; }
    bool Any() const { return AnyPose() || roll || focal; }
};

struct DroneFlightState {
    void* activeDrone = nullptr;
    void* baselineDrone = nullptr;
    bool hasOriginalLimits = false;
    float origMinY = -100.0f;
    float origMaxY = 100.0f;
    float origZoomMin = 28.0f;
    float origZoomMax = 280.0f;

    Vector3 initialPos{};
    Vector3 initialEuler{};
    float initialFocal = 50.0f;
    bool hasInitialPose = false;

    float horizontalScale = 1.0f;
    float verticalScale = 1.0f;
    float rotationScale = 1.0f;
    float tiltScale = 1.0f;
    float currentTiltAngle = 0.0f;
    bool tiltNeedsApply = false;
    float currentFocalLength = 50.0f;
    bool focalInitialized = false;

    PendingResets resets{};
};

// ==================== Internal State ====================
DroneFlightState droneFlight;

// ==================== Implementation & Slices ====================

// -------------------- CameraHost Command & Telemetry Bridge --------------------

void LoadDroneSpeedScalesFromConfig() {
    droneFlight.horizontalScale = Config::camera.horizontalScale.value;
    droneFlight.verticalScale = Config::camera.verticalScale.value;
    droneFlight.rotationScale = Config::camera.rotationScale.value;
    droneFlight.tiltScale = Config::camera.tiltScale.value;
}

void ApplyDroneCommand(const CameraHost::ControlCommand& cmd) {
    droneFlight.horizontalScale = std::clamp(cmd.horizontalScale, 0.10f, 50.00f);
    droneFlight.verticalScale = std::clamp(cmd.verticalScale, 0.10f, 50.00f);
    droneFlight.rotationScale = std::clamp(cmd.rotationScale, 0.10f, 5.00f);
    droneFlight.tiltScale = std::clamp(cmd.tiltScale, 0.10f, 5.00f);
    float clampedTilt = std::clamp(cmd.tiltAngle, -85.0f, 85.0f);
    if (std::abs(droneFlight.currentTiltAngle - clampedTilt) > 0.01f) {
        droneFlight.currentTiltAngle = clampedTilt;
        droneFlight.tiltNeedsApply = true;
    }
    droneFlight.resets.pitch |= cmd.resetPitch;
    droneFlight.resets.yaw |= cmd.resetYaw;
    droneFlight.resets.height |= cmd.resetHeight;
    droneFlight.resets.roll |= cmd.resetRoll;
    droneFlight.resets.focal |= cmd.resetFocal;
    droneFlight.resets.posX |= cmd.resetPosX;
    droneFlight.resets.posZ |= cmd.resetPosZ;
}

void PopulateDroneInitialTelemetry(CameraHost::TelemetrySnapshot& snap) {
    const float vel = kDroneBaseMoveSpeed * droneFlight.horizontalScale;
    snap.masterSpeed = droneFlight.horizontalScale;
    snap.horizontalScale = droneFlight.horizontalScale;
    snap.verticalScale = droneFlight.verticalScale;
    snap.rotationScale = droneFlight.rotationScale;
    snap.tiltScale = droneFlight.tiltScale;
    snap.sprintMultiplier = 1.0f;
    snap.tiltAngle = droneFlight.currentTiltAngle;
    snap.currentSpeedMps = vel;
    snap.currentSpeedKmh = vel * 3.6f;
    snap.isSprint = false;
    snap.noclipEnabled = false;
    snap.inPhotography = false;
    snap.focalLength = droneFlight.focalInitialized ? droneFlight.currentFocalLength : 50.0f;
}

void SaveDroneSpeedConfig() {
    Config::camera.horizontalScale = droneFlight.horizontalScale;
    Config::camera.verticalScale = droneFlight.verticalScale;
    Config::camera.rotationScale = droneFlight.rotationScale;
    Config::camera.tiltScale = droneFlight.tiltScale;
    Config::camera.Save();
    log_write<kLog>(
        L"[panorama] Drone camera speed config saved: H={:.2f}, V={:.2f}, R={:.2f}, T={:.2f}\n",
        droneFlight.horizontalScale, droneFlight.verticalScale, droneFlight.rotationScale, droneFlight.tiltScale
    );
}

void ResetDroneSpeedConfig() {
    Config::camera.Reset();
    LoadDroneSpeedScalesFromConfig();
    log_write<kLog>(L"[panorama] Drone camera speed config reset to defaults\n");
}

// -------------------- Bounds Unlocking & Lens Helpers --------------------

CinemachineLensSettings* GetDroneLens(void* drone) {
    void* vcam = unity::GetNativePtr(drone) ? _offSwitchVirtualCamera.Ref(drone) : nullptr;
    return unity::GetNativePtr(vcam) ? _offVcamLens.Ptr<CinemachineLensSettings>(vcam) : nullptr;
}

void SetDroneBoundsUnlocked(void* drone, bool unlocked) {
    if (!unity::GetNativePtr(drone)) return;
    if (!droneFlight.hasOriginalLimits) {
        droneFlight.origMinY = _offDroneMinY.Read<float>(drone);
        droneFlight.origMaxY = _offDroneMaxY.Read<float>(drone);
        droneFlight.origZoomMin = _offSwitchZoomMin.Read<float>(drone);
        droneFlight.origZoomMax = _offSwitchZoomMax.Read<float>(drone);
        droneFlight.hasOriginalLimits = true;
    }
    if (void* col = _offDroneCollider.Ref(drone); unity::GetNativePtr(col)) {
        _fnColliderSetEnabled(col, !unlocked, nullptr);
    }
    _offDroneMinY.Write<float>(drone, unlocked ? -100.0f : droneFlight.origMinY);
    _offDroneMaxY.Write<float>(drone, unlocked ? 100.0f : droneFlight.origMaxY);
    if (!unlocked) {
        _offSwitchZoomMin.Write<float>(drone, droneFlight.origZoomMin);
        _offSwitchZoomMax.Write<float>(drone, droneFlight.origZoomMax);
    }
}

float ReadDroneFocalLength(void* drone) {
    if (auto* lens = GetDroneLens(drone)) {
        if (lens->focalLength >= 5.0f && lens->focalLength <= 500.0f) return lens->focalLength;
        if (lens->fieldOfView > 0.01f) return CameraInput::FovToFocalLength(lens->fieldOfView);
    }
    if (void* mainCam = _fnGetMainCamera(nullptr)) {
        float focal = _fnGetCameraFocalLength(mainCam, nullptr);
        if (focal <= 0.01f) {
            focal = CameraInput::FovToFocalLength(_fnGetCameraFov(mainCam, nullptr));
        }
        if (focal >= 5.0f && focal <= 500.0f) return focal;
    }
    return 50.0f;
}

void PublishDroneTelemetry(void* drone, void* droneTr) {
    if (!unity::GetNativePtr(drone) || !unity::GetNativePtr(droneTr)) return;

    static ULONGLONG lastTelemetryTime = 0;
    const ULONGLONG now = GetTickCount64();
    if (now - lastTelemetryTime < 100) return;
    lastTelemetryTime = now;

    Vector3 worldPos{}, eulerAngles{};
    _fnTransformGetPos(&worldPos, droneTr, nullptr);
    _fnTransformGetEuler(&eulerAngles, droneTr, nullptr);

    float focal = droneFlight.focalInitialized ? droneFlight.currentFocalLength : ReadDroneFocalLength(drone);
    float fov = CameraInput::FocalLengthToFov(focal);
    if (auto* lens = GetDroneLens(drone); lens && lens->fieldOfView > 0.01f) {
        fov = lens->fieldOfView;
    }

    CameraHost::TelemetrySnapshot snap{};
    PopulateDroneInitialTelemetry(snap);
    snap.posX = worldPos.x;
    snap.posY = worldPos.y;
    snap.posZ = worldPos.z;
    snap.pitch = CameraInput::NormalizeAngle180(eulerAngles.x);
    snap.yaw = CameraInput::NormalizeAngle180(eulerAngles.y);
    snap.roll = CameraInput::NormalizeAngle180(eulerAngles.z);
    snap.focalLength = focal;
    snap.fov = fov;
    CameraHost::PushTelemetry(snap);
}

} // namespace

// ==================== Public API ====================

void InitDroneController() {
    Config::camera.Load();
    LoadDroneSpeedScalesFromConfig();

    CameraHost::RegisterBackend(
        "live_drone",
        {
            .applyCommand = ApplyDroneCommand,
            .populateInitialTelemetry = PopulateDroneInitialTelemetry,
            .saveSpeedConfig = SaveDroneSpeedConfig,
            .resetSpeedConfig = ResetDroneSpeedConfig,
        }
    );
}

void CaptureDroneInitialPose(void* drone, bool force) {
    if (!unity::GetNativePtr(drone)) return;
    if (droneFlight.hasInitialPose && droneFlight.baselineDrone == drone && !force) return;

    void* tr = unity::GetComponentTransform(drone);
    if (!unity::GetNativePtr(tr)) return;

    _fnTransformGetPos(&droneFlight.initialPos, tr, nullptr);
    _fnTransformGetEuler(&droneFlight.initialEuler, tr, nullptr);
    float focal = _offSwitchInitFocusLen.Read<float>(drone);
    float curFocal = ReadDroneFocalLength(drone);
    droneFlight.initialFocal = (focal >= 5.0f && focal <= 500.0f) ? focal : curFocal;
    droneFlight.currentFocalLength = curFocal;
    droneFlight.focalInitialized = true;
    droneFlight.baselineDrone = drone;
    droneFlight.hasInitialPose = true;
}

void SetLiveDroneSessionActive(bool active, void* drone) {
    if (active) {
        bool newlyEntered = (droneFlight.activeDrone == nullptr);
        if (newlyEntered) {
            LoadDroneSpeedScalesFromConfig();
            droneFlight.currentTiltAngle = 0.0f;
            droneFlight.tiltNeedsApply = false;
            droneFlight.resets = {};
        }
        if (droneFlight.activeDrone != drone) {
            SetDroneBoundsUnlocked(droneFlight.activeDrone, false);
            droneFlight.activeDrone = drone;
            droneFlight.hasOriginalLimits = false;
            SetDroneBoundsUnlocked(drone, true);
            CaptureDroneInitialPose(drone, false);
        }
        CameraInput::SetModeActive(CameraInput::Mode::LiveDrone, true);
        if (newlyEntered) {
            CameraHost::ActivateBackend("live_drone");
            if (Config::LiveDroneAutoOpen) CameraHost::Open();
            log_write<kLog>(L"[panorama] Live Drone flight controller active (drone={:p})\n", drone);
        }
        return;
    }

    if (droneFlight.activeDrone || CameraInput::IsModeActive(CameraInput::Mode::LiveDrone)) {
        SetDroneBoundsUnlocked(droneFlight.activeDrone, false);
        droneFlight.activeDrone = nullptr;
        droneFlight.hasOriginalLimits = false;
        droneFlight.currentTiltAngle = 0.0f;
        droneFlight.tiltNeedsApply = false;
        CameraInput::SetModeActive(CameraInput::Mode::LiveDrone, false);
        CameraHost::DeactivateBackend("live_drone");
        CameraHost::Close();
        log_write<kLog>(L"[panorama] Live Drone flight controller inactive\n");
    }
}

void ResetDroneFlightSession() {
    SetLiveDroneSessionActive(false);
    droneFlight.baselineDrone = nullptr;
    droneFlight.hasInitialPose = false;
}

void UpdateLiveDroneFlight(void* mgr, float dt) {
    void* selCam = unity::GetNativePtr(mgr) ? _offMgrCurrentSelectCamera.Ref(mgr) : nullptr;
    bool isDroneActive = Config::enabled && Config::LiveDroneFreecam && unity::GetNativePtr(selCam) &&
        unity::IsInstanceOf(selCam, &_clsDroneCam) && _offSwitchIsActive.Read<bool>(selCam);

    if (!isDroneActive) {
        SetLiveDroneSessionActive(false);
        return;
    }

    SetLiveDroneSessionActive(true, selCam);

    void* droneTr = unity::GetComponentTransform(selCam);
    if (!unity::GetNativePtr(droneTr)) return;

    const float stepDt = std::clamp(dt, 0.0005f, 0.1f);
    const CameraInput::FlightInput input = CameraInput::PollFlightInput(1.0f, 1.0f, 1.0f, 1.0f);

    Vector3 pos{}, euler{};
    _fnTransformGetPos(&pos, droneTr, nullptr);
    _fnTransformGetEuler(&euler, droneTr, nullptr);

    const PendingResets resets = std::exchange(droneFlight.resets, {});
    const bool movedInput = (input.moveX != 0.0f || input.moveZ != 0.0f || input.heightDelta != 0.0f);
    const bool rotatedInput = (input.yawDelta != 0.0f || input.pitchDelta != 0.0f);
    const bool anyPoseReset = resets.AnyPose();
    bool alignedToIdol = false;

    if (resets.Any()) {
        Vector3 alignedPos{}, alignedEuler{};
        if (TryReanchorDroneToIdol(alignedPos, alignedEuler)) {
            droneFlight.initialPos = alignedPos;
            droneFlight.initialEuler = alignedEuler;
            droneFlight.hasInitialPose = true;
            pos = alignedPos;
            euler = alignedEuler;
            alignedToIdol = true;
            log_write<kLog>(
                L"[panorama] HUD reset aligned Drone to idol pos=({:.2f},{:.2f},{:.2f}) euler=({:.1f},{:.1f},{:.1f})\n",
                pos.x, pos.y, pos.z, euler.x, euler.y, euler.z
            );
        }
    }

    if (movedInput) {
        const float yawRad = euler.y * CameraInput::kDegToRad;
        const float sinYaw = std::sin(yawRad);
        const float cosYaw = std::cos(yawRad);
        const float horizStep = kDroneBaseMoveSpeed * droneFlight.horizontalScale * stepDt;
        const float vertStep = kDroneBaseVertSpeed * droneFlight.verticalScale * stepDt;

        pos.x += (cosYaw * input.moveX + sinYaw * input.moveZ) * horizStep;
        pos.z += (-sinYaw * input.moveX + cosYaw * input.moveZ) * horizStep;
        pos.y += (-input.heightDelta) * vertStep;
    }

    if (rotatedInput) {
        const float rotStep = kDroneBaseRotSpeed * droneFlight.rotationScale * stepDt;
        euler.x = std::clamp(CameraInput::NormalizeAngle180(euler.x) - input.pitchDelta * rotStep, -85.0f, 85.0f);
        euler.y += input.yawDelta * rotStep;
    }

    if (!alignedToIdol && droneFlight.hasInitialPose) {
        if (resets.posX) pos.x = droneFlight.initialPos.x;
        if (resets.posZ) pos.z = droneFlight.initialPos.z;
        if (resets.height) pos.y = droneFlight.initialPos.y;
        if (resets.pitch) euler.x = CameraInput::NormalizeAngle180(droneFlight.initialEuler.x);
        if (resets.yaw) euler.y = droneFlight.initialEuler.y;
    }

    bool rollChanged = false;
    if (input.rollDelta != 0.0f) {
        droneFlight.currentTiltAngle = std::clamp(
            droneFlight.currentTiltAngle + input.rollDelta * kDroneBaseTiltSpeed * droneFlight.tiltScale * stepDt,
            -85.0f, 85.0f
        );
        rollChanged = true;
    }
    if (input.resetRoll || resets.roll) {
        droneFlight.currentTiltAngle = 0.0f;
        rollChanged = true;
    }

    if (movedInput || rotatedInput || anyPoseReset || alignedToIdol) {
        _fnDroneSetTransform(selCam, &pos, &euler, nullptr);
    }
    if (rollChanged || droneFlight.tiltNeedsApply || std::abs(droneFlight.currentTiltAngle) > 0.001f) {
        droneFlight.tiltNeedsApply = false;
        Vector3 finalEuler{};
        _fnTransformGetEuler(&finalEuler, droneTr, nullptr);
        finalEuler.z = droneFlight.currentTiltAngle;
        _fnTransformSetEuler(droneTr, &finalEuler, nullptr);
    }

    if (resets.focal || input.focalDelta != 0.0f) {
        if (!droneFlight.focalInitialized) {
            droneFlight.currentFocalLength = ReadDroneFocalLength(selCam);
            droneFlight.focalInitialized = true;
        }
        if (resets.focal) {
            droneFlight.currentFocalLength = (droneFlight.initialFocal >= 10.0f && droneFlight.initialFocal <= 300.0f)
                ? droneFlight.initialFocal
                : 50.0f;
        } else {
            droneFlight.currentFocalLength = std::clamp(
                droneFlight.currentFocalLength + input.focalDelta * kDroneBaseFocalSpeed * stepDt, 14.0f, 210.0f
            );
        }
        _offSwitchZoomMin.Write<float>(selCam, std::min(droneFlight.origZoomMin, 14.0f));
        _offSwitchZoomMax.Write<float>(selCam, std::max(droneFlight.origZoomMax, 210.0f));
        _fnSwitchSetZoomFocalLen(selCam, droneFlight.currentFocalLength, nullptr);
        if (auto* lens = GetDroneLens(selCam)) {
            lens->focalLength = droneFlight.currentFocalLength;
            lens->fieldOfView = CameraInput::FocalLengthToFov(droneFlight.currentFocalLength);
        }
    }

    PublishDroneTelemetry(selCam, droneTr);
}

} // namespace Live::Panorama
