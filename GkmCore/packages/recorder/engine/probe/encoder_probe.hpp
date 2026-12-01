#pragma once

#include <cstdint>
#include <vector>

#include "recorder/engine/session.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/buffer.h>
#include <libavutil/pixfmt.h>
}

namespace record::encode {

// Frame backend: D3D11 hwframes for live hook, nullptr for software probing (TUI / CLI).
struct ProbeInputs {
    AVBufferRef* nv12Frames = nullptr;
    AVBufferRef* p010Frames = nullptr;
    bool cuda444 = false;
    bool probe444 = false;
};

int32_t PixelFormatBit(AVPixelFormat format);
bool SupportsD3d11HwFrames(const AVCodec* codec);
void ProbeSoftwareFormatSupport(const AVCodec* codec, EncoderInfo& info);
bool ProbeOpen(const AVCodec* codec, AVPixelFormat format, AVBufferRef* framesRef);
std::vector<EncoderInfo> ProbeAllEncoders(const ProbeInputs& inputs);

} // namespace record::encode
