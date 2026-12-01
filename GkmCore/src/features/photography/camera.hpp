#pragma once

#include "view/camera/host.hpp"

namespace Photography {

void ApplyControlCommand(const CameraHost::ControlCommand& cmd);
void PopulateInitialTelemetry(CameraHost::TelemetrySnapshot& snap);
void SaveSpeedConfig();
void ResetSpeedConfig();

} // namespace Photography
