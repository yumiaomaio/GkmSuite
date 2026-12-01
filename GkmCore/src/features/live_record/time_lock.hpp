#pragma once

namespace LiveRecord {

constexpr int kDefaultRecordFps = 60;
constexpr int kMinRecordFps = 1;
constexpr int kMaxRecordFps = 240;

void SetRecordingFps(int fps);
bool ApplyTimeLock(void* timelineController);
void ReleaseTimeLock(const wchar_t* reason);

} // namespace LiveRecord
