#pragma once

namespace Render::Camera {

void SetAspectEnabled(bool enabled);
bool IsAspectEnabled();
void ApplyAspect();
void RestoreAspect(bool clearState);

void SyncLiveAspectAndFocal(bool enabled);
void RefreshFocalLen();
void ClearFocalCam();

} // namespace Render::Camera
