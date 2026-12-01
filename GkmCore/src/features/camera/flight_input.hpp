#pragma once

#include <cmath>
#include <cstdint>
#include <numbers>

namespace CameraInput {

constexpr float kHalfSensorHeight = 12.0f;
constexpr float kDegToRad = std::numbers::pi_v<float> / 180.0f;
constexpr float kRadToDeg = 180.0f / std::numbers::pi_v<float>;

inline float FovToFocalLength(float fovDeg) {
    if (fovDeg <= 0.01f) return 0.0f;
    const float tanHalf = std::tan(fovDeg * kDegToRad * 0.5f);
    return tanHalf > 0.001f ? (kHalfSensorHeight / tanHalf) : 0.0f;
}

inline float FocalLengthToFov(float focalLength) {
    if (focalLength <= 0.01f) return 0.0f;
    return 2.0f * std::atan(kHalfSensorHeight / focalLength) * kRadToDeg;
}

inline float NormalizeAngle180(float angle) {
    angle = std::fmod(angle, 360.0f);
    if (angle > 180.0f) angle -= 360.0f;
    if (angle < -180.0f) angle += 360.0f;
    return angle;
}

enum class Mode : uint8_t {
    Photography = 0,
    LiveDrone,
};

struct FlightInput {
    float moveX = 0.0f;
    float moveZ = 0.0f;
    float yawDelta = 0.0f;
    float pitchDelta = 0.0f;
    float heightDelta = 0.0f;
    float rollDelta = 0.0f;
    float focalDelta = 0.0f;

    bool resetRoll = false;
    bool toggleNoclip = false;
    bool togglePanel = false;
};

void SetModeActive(Mode mode, bool active);
bool IsModeActive(Mode mode);
bool IsAnyActive();

FlightInput PollFlightInput(float rotateStep, float tiltStep, float yStep, float focalStep = 0.5f);

} // namespace CameraInput
