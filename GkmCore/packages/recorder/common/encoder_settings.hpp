#pragma once

#include <string>

#include "recorder/common/record_limits.hpp"

namespace record {

enum class ColorRangeMode : int {
    kLimited = 0,
    kFull = 1,
};

constexpr ColorRangeMode DefaultColorRange(bool /*hdr*/) {
    return ColorRangeMode::kFull;
}

// SDR recording always uses full range; HDR respects the requested limited/full mode.
constexpr bool ResolveLimitedRange(ColorRangeMode mode, bool hdr) {
    if (!hdr) return false;
    return mode == ColorRangeMode::kLimited;
}

struct EncoderSettings {
    std::string encoder;
    std::string pixelFormat;
    std::string container = "mp4";
    int outWidth = 0; // 0 keeps capture width
    int outHeight = 0; // 0 keeps capture height
    std::string avOptions; // "key=value;key=value"; values may contain '=' and ':'
    std::string movflags;
    int ioBufferMb = 0; // 0 = libavformat default; max kMaxIoBufferMb
    bool hdr = false;
    ColorRangeMode colorRange = ColorRangeMode::kFull;
    float hdrPaperWhiteNits = kHdrPaperWhiteDefault;
    float hdrMaxNits = kHdrMaxNitsDefault;
    bool hdrRollOff = true;
    bool hdrClli = false;
    std::string path; // UTF-8 absolute output path
};

} // namespace record
