#pragma once

namespace Render::LivePhoto {

// Session-only capture options (never persisted to config.json).
struct PhotoOptions {
    int ratio = 0;
    int fitMode = 0;
    int maxResolution = 3840;
};

PhotoOptions GetOptions();
void SetOptions(int ratio, int fitMode, int maxResolution);

// Resolved capture aspect ("Auto" resolves to the live expand mode, so callers never see it).
enum class AspectMode { Native, Lock16_9, Lock21_9, FollowScreen };

AspectMode ResolveAspectMode(float physAspect);

// 1 = 16:9, 2 = 21:9, 3 = follow screen.
int GetEffectiveRatio();

float DetermineDesiredAspect(float sourceAspect, float physAspect);

} // namespace Render::LivePhoto
