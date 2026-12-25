#pragma once

#include "core/util/event.hpp"

#include <optional>

namespace Render::VLSRP {

struct TargetSize {
    int width = 0;
    int height = 0;
};

inline Event<void()> RenderTargetChanged;

bool UpdateRenderTarget();
float GetLiveNativeAspect();
[[nodiscard]] std::optional<TargetSize> GetRenderTargetSize();
[[nodiscard]] std::optional<TargetSize> EstimateLandscapeSize(float supersampleRatio);
void* ActiveCameraController();
void ResetLiveNativeAspect();

// 0 = disabled; single-session short-edge override (not persisted).
void SetTemporaryTargetShortEdge(int shortEdge);
void ClearTemporaryTargetShortEdge();
int GetTemporaryTargetShortEdge();

} // namespace Render::VLSRP
