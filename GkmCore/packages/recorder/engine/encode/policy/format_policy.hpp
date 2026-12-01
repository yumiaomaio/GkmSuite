#pragma once

#include "recorder/engine/session.hpp"

#include <cstdint>
#include <string>
#include <string_view>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/dict.h>
#include <libavutil/pixfmt.h>
}

namespace record::encode {

struct ResolvedEncoderConfig {
    const AVCodec* codec = nullptr;
    std::string encoderName;
    AVPixelFormat pixelFormat = AV_PIX_FMT_YUV420P;
    int bitDepth = 8;
    int width = 0;
    int height = 0;
};

struct CpuReadbackPlan {
    int bitDepth = 8;
    bool fullChroma = false;
    bool tryGpuConvert = true;
    bool requiresGpuConvert = false;
    bool validPixelFormat = true;
};

bool IsSupportedCodecFamily(std::string_view family);
int ResolveEncoderKind(std::string_view name);
bool ResolveSoftwareOutputSize(const StartParams& params, int& outWidth, int& outHeight);
CpuReadbackPlan ResolveCpuReadbackPlan(const EncoderSettings& settings, int cpuInput);
bool ResolvePixelFormatAndDimensions(
    bool hardware, const StartParams& params, int inputFormat, AVDictionary** dictOut, ResolvedEncoderConfig& configOut,
    int32_t* statusOut
);

} // namespace record::encode
