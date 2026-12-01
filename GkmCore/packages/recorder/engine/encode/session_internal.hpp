#pragma once

#include "recorder/engine/session.hpp"
#include "recorder/engine/encode/frame_writer.hpp"
#include "recorder/engine/encode/muxer.hpp"
#include "recorder/engine/encode/policy/color_metadata.hpp"

#include <cstdint>
#include <memory>
#include <string>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/buffer.h>
#include <libavutil/dict.h>
#include <libavutil/frame.h>
#include <libavutil/pixfmt.h>
}

namespace record::encode {

struct D3d11State;
struct Cuda444State;
struct SoftwareSwsState;

// Both D3D11 NV12/P010 and CUDA 4:4:4 consume the bottom-up Unity render target; keep one constant
// so both hardware paths flip rows identically in the vertex shader.
inline constexpr bool kFlipSourceRows = true;

struct EncodeSession {
    AVCodecContext* codecContext = nullptr;
    AVPacket* packet = nullptr;
    FrameWriter frameWriter;
    bool ownsMuxer = false;
    bool stopping = false;

    int width = 0;
    int height = 0;
    int sourceWidth = 0;
    int sourceHeight = 0;
    int fps = 60;
    int bitDepth = 8;
    ColorProfile color = {};
    int64_t framesSubmitted = 0;
    int64_t lastPts = 0;
    bool hasLastPts = false;
    std::string encoderName;

    std::unique_ptr<D3d11State> d3d11;
    std::unique_ptr<Cuda444State> cuda444;
    std::unique_ptr<SoftwareSwsState> software;

    EncodeSession() = default;
    ~EncodeSession();
    EncodeSession(const EncodeSession&) = delete;
    EncodeSession& operator=(const EncodeSession&) = delete;
};

bool FailStatus(int32_t* statusOut, int32_t status);
int64_t MakePts(EncodeSession& session, int64_t timestampNs);
bool EnqueueEncodedFrame(EncodeSession& session, AVFrame* frame, int64_t timestampNs);

bool OpenCodecAndMuxer(
    EncodeSession& session, const AVCodec* codec, const char* name, const std::wstring& path,
    const std::string& container, int width, int height, int fps, AVPixelFormat pixFmt, int bitDepth,
    const ColorProfile& color, AVChromaLocation chromaLocation, AVBufferRef* hwFramesRef, AVDictionary** codecOptions,
    int32_t* statusOut, const MuxerOptions& muxerOptions
);

AVFrame* AcquireHwFrame(EncodeSession& session, AVBufferRef* framesRef, const wchar_t* tag);
bool ScaleSourceIfNeeded(const EncodeSession& session, void* sourceTexture, void*& conversionSource);

} // namespace record::encode
