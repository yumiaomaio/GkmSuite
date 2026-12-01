#pragma once

#include "features/live_record/controller.hpp"

namespace LiveRecord {

struct LiveTarget {
    void* renderTexture = nullptr;
    void* nativeTexture = nullptr;
    int width = 0;
    int height = 0;
};

struct TimelineInfo {
    void* director = nullptr;
    double time = -1.0;
    double duration = -1.0;
};

void* ResolveTimelineController();
bool FindLiveRenderTarget(LiveTarget& target, bool logFailure = true, bool requireHdrTarget = false);
void* ResolveSubmissionNativeTexture(void* renderTexture, int width, int height, bool hdr);
bool SameRenderTarget(void* controller, void* texture);
bool RenderTargetSizeMatches(void* texture, int width, int height);
bool IsAspectMatched(int width, int height);

TimelineInfo QueryTimeline(void*& cachedMasterDirector, double cachedDuration);
float GetGameTime();
bool RewindAndResumeLive();
void ResumeLiveIfPresent();

LookState SampleLookState(bool& needsRetry);

} // namespace LiveRecord
