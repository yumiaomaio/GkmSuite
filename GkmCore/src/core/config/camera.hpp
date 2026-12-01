#pragma once

#include "core/config/base.hpp"

namespace Config {

struct CameraSpeedConfigGroup : ConfigGroup {
    CameraSpeedConfigGroup() : ConfigGroup(L"camera_config.json") {}

    ConfigFloat horizontalScale{ *this, 1.00f, L"horizontal_scale" };
    ConfigFloat verticalScale{ *this, 1.00f, L"vertical_scale" };
    ConfigFloat rotationScale{ *this, 1.00f, L"rotation_scale" };
    ConfigFloat tiltScale{ *this, 1.00f, L"tilt_scale" };
};

inline CameraSpeedConfigGroup camera;

} // namespace Config
