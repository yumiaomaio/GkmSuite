#pragma once

namespace Render::Camera {

void SetAspectEnabled(bool enabled);
bool IsAspectEnabled();
void ApplyAspect();
void RestoreAspect();

void SyncLiveAspectAndFocal(bool enabled);
void RefreshFocalLen();
void ClearFocalCam();

} // namespace Render::Camera
