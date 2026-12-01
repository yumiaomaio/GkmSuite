#pragma once

namespace CameraHost {

struct TelemetrySnapshot {
    float posX;
    float posY;
    float posZ;
    float pitch;
    float yaw;
    float roll;
    float tiltAngle;
    float masterSpeed;
    float horizontalScale;
    float verticalScale;
    float rotationScale;
    float tiltScale;
    float sprintMultiplier;
    float currentSpeedMps;
    float currentSpeedKmh;
    bool isSprint;
    bool noclipEnabled;
    bool inPhotography;
    float focalLength;
    float fov;
};

struct ControlCommand {
    float masterSpeed = 1.0f;
    float horizontalScale = 1.0f;
    float verticalScale = 1.0f;
    float rotationScale = 1.0f;
    float tiltScale = 1.0f;
    float sprintMultiplier = 3.5f;
    float tiltAngle = 0.0f;
    bool noclipEnabled = false;
    bool resetTilt = false;
    bool resetPitch = false;
    bool resetYaw = false;
    bool resetHeight = false;
    bool resetRoll = false;
    bool resetFocal = false;
    bool resetPosX = false;
    bool resetPosZ = false;
};

struct BackendCallbacks {
    void (*applyCommand)(const ControlCommand& cmd) = nullptr;
    void (*populateInitialTelemetry)(TelemetrySnapshot& snap) = nullptr;
    void (*saveSpeedConfig)() = nullptr;
    void (*resetSpeedConfig)() = nullptr;
};

void RegisterBackend(const char* name, const BackendCallbacks& callbacks, bool makeDefault = false);
void ActivateBackend(const char* name);
void DeactivateBackend(const char* name);

void Initialize();
void Open();
void Close();
void Toggle();
void PushTelemetry(const TelemetrySnapshot& data);
bool IsActive();

} // namespace CameraHost
