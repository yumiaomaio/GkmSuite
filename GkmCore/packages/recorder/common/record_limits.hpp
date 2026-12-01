#pragma once

#include <array>
#include <string_view>

namespace record {

// Containers accepted on the wire. "mkv" is accepted as an input alias (see IsMatroska).
inline constexpr std::array<std::string_view, 2> kContainers{"mp4", "matroska"};

// User-facing recording frame-rate range. The engine's timelock clamps lower (time_lock.hpp).
inline constexpr int kRecordFpsMin = 30;
inline constexpr int kRecordFpsMax = 240;
inline constexpr int kRecordFpsDefault = 60;

// Output frame dimension bounds (0 means native capture size).
inline constexpr int kOutDimensionMin = 16;
inline constexpr int kOutDimensionMax = 8192;

// Temporary absolute Live render-target short edge requested by a recording. Runtime-only: the
// hook never persists it, and it is cleared when the session ends or Live exits.
inline constexpr int kLiveTargetShortEdgeMin = 128;
inline constexpr int kLiveTargetShortEdgeMax = 16384;

// Temporary Live supersample area ratio bounds (0 keeps the current game setting).
inline constexpr float kSupersampleMin = 1.0f;
inline constexpr float kSupersampleMax = 16.0f;

// Look override discrete ranges (-1 keeps the current game setting).
inline constexpr int kExpandModeMin = 0;
inline constexpr int kExpandModeMax = 3;
inline constexpr int kSweatLevelMin = 0;
inline constexpr int kSweatLevelMax = 2;

// HDR10 mastering / paper-white luminance defaults and bounds (nits).
inline constexpr float kHdrPaperWhiteDefault = 203.0f;
inline constexpr float kHdrPaperWhiteMin = 50.0f;
inline constexpr float kHdrPaperWhiteMax = 500.0f;
inline constexpr float kHdrMaxNitsDefault = 4000.0f;
inline constexpr float kHdrMaxNitsMax = 10000.0f;

// Custom muxer write buffer ceiling in MiB (0 uses libavformat default).
inline constexpr int kMaxIoBufferMb = 512;

constexpr bool IsMatroska(std::string_view container) {
    return container == "matroska" || container == "mkv";
}

constexpr bool IsContainer(std::string_view container) {
    return container == "mp4" || IsMatroska(container);
}

} // namespace record
