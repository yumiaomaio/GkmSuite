#pragma once

#include "core/config/enums.hpp"
#include "core/util/event.hpp"

#include <string_view>

namespace Render {

using Config::Enums::LiveExpandMode;

struct ResolutionPolicy {
    std::wstring_view srcName = L"other";
    bool isLive = false;
    float supersampleRatio = 1.0f;
    bool shouldExpand = true;
    float targetAspect = 0.0f;
};

inline Event<void(LiveExpandMode)> LiveExpandModeChanged;
inline Event<void()> LiveRenderTargetChanged;
inline Event<void(bool)> AdvExpandChanged;

void SetLiveExpandMode(LiveExpandMode mode, bool saveConfig = true);
void CycleLiveExpandMode();
float GetCurrentLiveTargetAspect();
ResolutionPolicy ResolveResolutionPolicy(float physAspect);

bool ShouldExpandAdv();
bool ShouldStretchVerticalAdv();
void SetAdvExpanded(bool enabled, bool saveConfig = true);
void ToggleAdvExpand();

} // namespace Render
