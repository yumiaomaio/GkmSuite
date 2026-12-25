#pragma once

#include "core/config/enums.hpp"
#include "core/util/event.hpp"

#include <cstdint>
#include <string_view>

namespace Render {

using Config::Enums::LiveExpandMode;

inline constexpr float kAspect16_9 = 16.0f / 9.0f;
inline constexpr float kAspect21_9 = 2.35f;
inline constexpr float kAdvVertBaselineAspect = 0.75f;

enum class LiveSyncAction : uint8_t {
    Restore,
    Apply,
};

enum class AdvSyncAction : uint8_t {
    RestoreAndClear,
    RestoreKeepState,
    Apply,
};

struct ResolutionPolicy {
    std::wstring_view srcName = L"other";
    bool isLive = false;
    float supersampleRatio = 1.0f;
    bool shouldExpand = true;
    float targetAspect = 0.0f;
};

struct FocalPolicy {
    std::wstring_view srcName = L"";
    float scale = 1.0f;
    float baseAspect = 0.0f;
    float targetAspect = 0.0f;
};

inline Event<void(LiveExpandMode)> LiveExpandModeChanged;
inline Event<void(LiveSyncAction)> LiveLayoutSync;
inline Event<void(AdvSyncAction)> AdvLayoutSync;

void SetLiveExpandMode(LiveExpandMode mode, bool saveConfig = true);
void CycleLiveExpandMode();
bool SetLiveSupersample(float ratio, bool saveConfig = true, bool rebuildRt = true);
float GetCurrentLiveTargetAspect();
float ResolveCameraTargetAspect();
ResolutionPolicy ResolveResolutionPolicy(float physAspect);
FocalPolicy ResolveFocalPolicy(bool camHookEnabled);

bool ShouldExpandVerticalAdv();
bool ShouldStretchVerticalAdv();
void SetAdvExpanded(bool enabled, bool saveConfig = true);
void ToggleAdvExpand();

} // namespace Render
