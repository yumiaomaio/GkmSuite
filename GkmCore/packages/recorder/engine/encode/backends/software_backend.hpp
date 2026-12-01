#pragma once

#include "recorder/engine/session.hpp"
#include "recorder/engine/encode/policy/format_policy.hpp"

#include <cstdint>

extern "C" {
#include <libavutil/buffer.h>
#include <libavutil/dict.h>
#include <libavutil/pixfmt.h>
#include <libswscale/swscale.h>
}

namespace record::encode {

struct EncodeSession;

struct SoftwareSwsState {
    SwsContext* sws = nullptr;
    AVBufferPool* framePool = nullptr;
    int inputFormat = kCpuInputRgba;
    AVPixelFormat sourceFormat = AV_PIX_FMT_NONE;
    AVPixelFormat pixelFormat = AV_PIX_FMT_NONE;
    int linesizes[4] = {};
    bool canDirectCopy = false;

    ~SoftwareSwsState();
};

bool StartSoftwareBackendSession(
    EncodeSession& session, const StartParams& params, int inputFormat, const ResolvedEncoderConfig& resolved,
    AVDictionary** codecOptions, int32_t* statusOut
);

bool AppendSoftwareRgba(
    EncodeSession& session, const uint8_t* pixels, int width, int height, int rowPitch, int64_t timestampNs,
    bool topDown
);

bool AppendSoftwareSemiPlanar(
    EncodeSession& session, const uint8_t* pixels, int width, int height, int bitDepth, int64_t timestampNs,
    bool topDown
);

bool AppendSoftwareYuv444(
    EncodeSession& session, const uint8_t* pixels, int width, int height, int bitDepth, int64_t timestampNs,
    bool topDown
);

} // namespace record::encode
