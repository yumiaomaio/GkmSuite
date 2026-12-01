/**
 * @file cuda_backend.cpp
 * @brief CUDA 4:4:4 hardware-frame encoding backend via D3D11-CUDA plane interop.
 *
 * Key Mechanisms:
 * - Initializes CUDA context matching the D3D11 adapter LUID and allocates AV_PIX_FMT_CUDA frames.
 * - Converts source textures to planar 4:4:4 D3D11 targets and copies planes into CUDA frames via PlaneCopier.
 */
#include "recorder/engine/encode/backends/cuda_backend.hpp"

#include "../../../common/util/log.hpp"
#include "recorder/engine/encode/session_internal.hpp"
#include "recorder/engine/gpu/convert.hpp"
#include "recorder/engine/encode/ffmpeg/cuda_bridge.hpp"

#include <utility>

extern "C" {
#include <libavutil/frame.h>
#include <libavutil/hwcontext.h>
#include <libavutil/pixfmt.h>
}

namespace record::encode {

namespace {

// ==================== Constants & Helpers ====================

constexpr bool kLog = true;

AVBufferRef* CreateCudaFramesContext(AVPixelFormat swFormat, int width, int height) {
    AVBufferRef* device = cuda::DeviceRef();
    if (!device) return nullptr;
    AVBufferRef* frames = av_hwframe_ctx_alloc(device);
    if (!frames) return nullptr;
    auto* context = reinterpret_cast<AVHWFramesContext*>(frames->data);
    context->format = AV_PIX_FMT_CUDA;
    context->sw_format = swFormat;
    context->width = width;
    context->height = height;
    if (av_hwframe_ctx_init(frames) < 0) {
        av_buffer_unref(&frames);
        return nullptr;
    }
    return frames;
}

} // namespace

// ==================== Lifecycle & Frame Submission ====================

Cuda444State::~Cuda444State() {
    copier.reset();
    if (framesRef) av_buffer_unref(&framesRef);
}

bool StartCuda444Session(
    EncodeSession& session, ID3D11Device* device, ID3D11DeviceContext* context, const ResolvedEncoderConfig& resolved,
    const std::wstring& path, const EncoderSettings& settings, int fps, const ColorProfile& color,
    AVDictionary** codecOptions, void* sourceTexture, int32_t* statusOut
) {
    if (!cuda::InitializeFor(device)) {
        log_write<kLog>(L"[record] avcodec: 4:4:4 requested but the CUDA interop is unavailable\n");
        return FailStatus(statusOut, kStatusCudaUnavailable);
    }

    auto cudaState = std::make_unique<Cuda444State>();
    cudaState->device = device;
    cudaState->context = context;
    cudaState->framesRef = CreateCudaFramesContext(resolved.pixelFormat, resolved.width, resolved.height);
    if (!cudaState->framesRef) {
        log_write<kLog>(L"[record] avcodec: CUDA frames context init failed\n");
        return FailStatus(statusOut, kStatusHwFramesInit);
    }

    gpu::Plane444Targets targets{};
    if (!gpu::Prepare444Planes(sourceTexture, resolved.width, resolved.height, resolved.bitDepth, targets)) {
        log_write<kLog>(L"[record] avcodec: 4:4:4 plane targets failed\n");
        return FailStatus(statusOut, kStatusHwFramesInit);
    }
    cudaState->copier.reset(
        cuda::PlaneCopier::Create(
            targets.yTexture, targets.uTexture, targets.vTexture, resolved.width, resolved.height,
            resolved.bitDepth == 10 ? 2 : 1
        )
    );
    if (!cudaState->copier) {
        log_write<kLog>(L"[record] avcodec: CUDA plane registration failed\n");
        return FailStatus(statusOut, kStatusCudaUnavailable);
    }

    AVBufferRef* framesRef = cudaState->framesRef;
    session.cuda444 = std::move(cudaState);

    if (!OpenCodecAndMuxer(
            session, resolved.codec, resolved.encoderName.c_str(), path, settings.container, resolved.width,
            resolved.height, fps, AV_PIX_FMT_CUDA, resolved.bitDepth, color, AVCHROMA_LOC_UNSPECIFIED, framesRef,
            codecOptions, statusOut, {settings.movflags, settings.ioBufferMb}
        )) {
        return false;
    }

    if (!session.frameWriter.Start(session.codecContext, session.packet, true)) {
        return FailStatus(statusOut, session.frameWriter.IsAbandoned() ? kStatusEngineWedged : kStatusCodecAlloc);
    }
    log_write<kLog>(
        L"[record] avcodec: recording started (CUDA 4:4:4), encoder='{}' {}x{} @{}fps\n",
        utf8_to_wstr(resolved.encoderName), resolved.width, resolved.height, fps
    );
    return true;
}

bool AppendCudaTexture(EncodeSession& session, void* sourceTexture, int64_t timestampNs) {
    if (!session.cuda444 || !session.cuda444->framesRef) return false;

    AVFrame* frame = AcquireHwFrame(session, session.cuda444->framesRef, L"CUDA");
    if (!frame) return false;

    void* conversionSource = nullptr;
    if (!ScaleSourceIfNeeded(session, sourceTexture, conversionSource)) {
        av_frame_free(&frame);
        return false;
    }

    const gpu::ConvertOptions convertOptions = session.color.ToConvertOptions();
    if (!gpu::ConvertTo444Planes(
            conversionSource, session.bitDepth, session.width, session.height, kFlipSourceRows, convertOptions
        )) {
        log_write<kLog>(L"[record] avcodec: 4:4:4 plane conversion failed\n");
        av_frame_free(&frame);
        return false;
    }
    if (!session.cuda444->copier->CopyTo(frame)) {
        log_write<kLog>(L"[record] avcodec: CUDA plane copy failed\n");
        av_frame_free(&frame);
        return false;
    }
    return EnqueueEncodedFrame(session, frame, timestampNs);
}

} // namespace record::encode
