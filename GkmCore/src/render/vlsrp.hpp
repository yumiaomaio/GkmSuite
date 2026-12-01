#pragma once

namespace Render::VLSRP {

bool UpdateRenderTarget();
float GetLiveNativeAspect();
bool GetRenderTargetSize(int& width, int& height);
bool EstimateLandscapeSize(float supersampleRatio, int& width, int& height);
void* ActiveCameraController();
void ResetLiveNativeAspect();

// 0 = disabled; single-session short-edge override (not persisted).
void SetTemporaryTargetShortEdge(int shortEdge);
void ClearTemporaryTargetShortEdge();
int GetTemporaryTargetShortEdge();

} // namespace Render::VLSRP
