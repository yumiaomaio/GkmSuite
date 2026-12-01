/**
 * @file software_backend.cpp
 * @brief CPU frame pool, sws_scale color/dimension conversion, and direct-copy fast paths.
 *
 * Key Mechanisms:
 * - Pools 32-byte-aligned AVFrame backing buffers with SIMD tail padding via AVBufferPool.
 * - Bypasses sws_scale with av_image_copy_plane when top-down inputs match output format and dimensions.
 */
#include "recorder/engine/encode/backends/software_backend.hpp"

#include "recorder/common/util/log.hpp"
#include "recorder/engine/encode/policy/color_metadata.hpp"
#include "recorder/engine/encode/session_internal.hpp"

#include <algorithm>
#include <memory>
#include <utility>

extern "C" {
#include <libavutil/frame.h>
#include <libavutil/imgutils.h>
#include <libavutil/pixdesc.h>
}

namespace record::encode {

namespace {

// ==================== Constants & Helpers ====================

constexpr bool kLog = true;
constexpr double kLanczosDownscaleRatio = 1.5;
constexpr size_t kCpuFramePoolPadding = 64;

int SelectSoftwareScaleFlags(
    int srcWidth, int srcHeight, int dstWidth, int dstHeight, int inputFormat,
    bool destinationSubsamplesChromaHorizontally
) {
    if (srcWidth <= dstWidth && srcHeight <= dstHeight) return SWS_BICUBIC | SWS_ACCURATE_RND;

    const double ratio = std::max(static_cast<double>(srcWidth) / dstWidth, static_cast<double>(srcHeight) / dstHeight);
    if (ratio < kLanczosDownscaleRatio) return SWS_AREA | SWS_ACCURATE_RND;
    if (inputFormat == kCpuInputNv12 || !destinationSubsamplesChromaHorizontally) {
        return SWS_LANCZOS | SWS_ACCURATE_RND;
    }
    return SWS_LANCZOS | SWS_FULL_CHR_H_INP | SWS_ACCURATE_RND;
}

const char* ScaleFlagsName(int flags) {
    if (flags & SWS_LANCZOS) return (flags & SWS_FULL_CHR_H_INP) ? "lanczos+full-chroma" : "lanczos";
    if (flags & SWS_AREA) return "area";
    if (flags & SWS_BICUBIC) return "bicubic";
    return "default";
}

bool InitCpuFramePool(SoftwareSwsState& sw, AVPixelFormat pixFmt, int width, int height) {
    if (av_image_fill_linesizes(sw.linesizes, pixFmt, width) < 0) return false;

    ptrdiff_t ptrLinesizes[4]{};
    for (int i = 0; i < 4; ++i) {
        if (sw.linesizes[i] > 0) {
            sw.linesizes[i] = (sw.linesizes[i] + 31) & ~31;
        }
        ptrLinesizes[i] = sw.linesizes[i];
    }

    size_t planeSizes[4]{};
    if (av_image_fill_plane_sizes(planeSizes, pixFmt, height, ptrLinesizes) < 0) return false;

    size_t totalBytes = 0;
    for (size_t planeSize: planeSizes)
        totalBytes += planeSize;
    if (totalBytes == 0) return false;

    // Reserve tail padding so swscale and codec SIMD loads never read past the buffer end.
    sw.framePool = av_buffer_pool_init2(
        totalBytes + kCpuFramePoolPadding, nullptr,
        [](void*, size_t size) -> AVBufferRef* { return av_buffer_alloc(size); }, nullptr
    );
    return sw.framePool != nullptr;
}

AVFrame* AllocateCpuFrame(const EncodeSession& session) {
    const SoftwareSwsState* sw = session.software.get();
    if (!sw || !sw->framePool) return nullptr;

    AVFrame* frame = av_frame_alloc();
    if (!frame) return nullptr;
    frame->format = sw->pixelFormat;
    frame->width = session.width;
    frame->height = session.height;

    AVBufferRef* buf = av_buffer_pool_get(sw->framePool);
    if (!buf || !buf->data) {
        av_buffer_unref(&buf);
        av_frame_free(&frame);
        return nullptr;
    }
    frame->buf[0] = buf;
    for (int i = 0; i < 4; ++i)
        frame->linesize[i] = sw->linesizes[i];
    if (av_image_fill_pointers(frame->data, sw->pixelFormat, session.height, buf->data, frame->linesize) < 0) {
        av_frame_free(&frame);
        return nullptr;
    }
    return frame;
}

bool EnsureSwsContext(const EncodeSession& session, int* outFlags = nullptr) {
    SoftwareSwsState* sw = session.software.get();
    if (!sw) return false;
    if (sw->sws) return true;

    const AVPixFmtDescriptor* const destinationDesc = av_pix_fmt_desc_get(sw->pixelFormat);
    const bool destinationSubsamplesChroma = destinationDesc && destinationDesc->log2_chroma_w == 1;
    const int swsFlags = SelectSoftwareScaleFlags(
        session.sourceWidth, session.sourceHeight, session.width, session.height, sw->inputFormat,
        destinationSubsamplesChroma
    );
    if (outFlags) *outFlags = swsFlags;

    sw->sws = sws_getContext(
        session.sourceWidth, session.sourceHeight, sw->sourceFormat, session.width, session.height, sw->pixelFormat,
        swsFlags, nullptr, nullptr, nullptr
    );
    if (!sw->sws) return false;

    const bool dstFullRange = !session.color.limitedRange;
    const bool srcFullRange = sw->inputFormat == kCpuInputRgba ? true : dstFullRange;
    session.color.ApplyToSwsContext(sw->sws, srcFullRange, dstFullRange);
    return true;
}

bool SubmitDirectPlanes(
    EncodeSession& session, const uint8_t* const srcPlanes[3], const int srcStrides[3], const int byteWidths[3],
    const int heights[3], int planeCount, int64_t timestampNs
) {
    if (session.frameWriter.IsFailed() || session.frameWriter.IsStopping()) return false;
    AVFrame* frame = AllocateCpuFrame(session);
    if (!frame) {
        log_write<kLog>(L"[record] avcodec: cpu frame allocation failed\n");
        return false;
    }
    for (int i = 0; i < planeCount; ++i) {
        av_image_copy_plane(frame->data[i], frame->linesize[i], srcPlanes[i], srcStrides[i], byteWidths[i], heights[i]);
    }
    return EnqueueEncodedFrame(session, frame, timestampNs);
}

bool SubmitSwsFrame(
    EncodeSession& session, const uint8_t* const sourceRows[4], const int sourceStride[4], int64_t timestampNs,
    const wchar_t* label
) {
    if (session.frameWriter.IsFailed() || session.frameWriter.IsStopping()) return false;
    if (!EnsureSwsContext(session)) {
        log_write<kLog>(L"[record] avcodec: sws_getContext ({}) failed\n", label);
        return false;
    }

    AVFrame* frame = AllocateCpuFrame(session);
    if (!frame) {
        log_write<kLog>(L"[record] avcodec: cpu frame allocation failed\n");
        return false;
    }

    const int scaled = sws_scale(
        session.software->sws, sourceRows, sourceStride, 0, session.sourceHeight, frame->data, frame->linesize
    );
    if (scaled < 0) {
        log_write<kLog>(L"[record] avcodec: sws_scale ({}) failed ({})\n", label, scaled);
        av_frame_free(&frame);
        return false;
    }

    return EnqueueEncodedFrame(session, frame, timestampNs);
}

} // namespace

// ==================== Lifecycle & Frame Submission ====================

SoftwareSwsState::~SoftwareSwsState() {
    if (sws) sws_freeContext(sws);
    if (framePool) av_buffer_pool_uninit(&framePool);
}

bool StartSoftwareBackendSession(
    EncodeSession& session, const StartParams& params, int inputFormat, const ResolvedEncoderConfig& resolved,
    AVDictionary** codecOptions, int32_t* statusOut
) {
    const auto& settings = params.settings;
    const auto& context = params.context;

    const ColorProfile color = ColorProfile::FromSettings(settings);
    const AVChromaLocation chromaLocation =
        (inputFormat == kCpuInputNv12 && context.width == resolved.width && context.height == resolved.height)
        ? AVCHROMA_LOC_CENTER
        : AVCHROMA_LOC_UNSPECIFIED;
    if (!OpenCodecAndMuxer(
            session, resolved.codec, resolved.encoderName.c_str(), utf8_to_wstr(settings.path), settings.container,
            resolved.width, resolved.height, context.fps, resolved.pixelFormat, resolved.bitDepth, color,
            chromaLocation, nullptr, codecOptions, statusOut, {settings.movflags, settings.ioBufferMb}
        )) {
        return false;
    }

    auto sw = std::make_unique<SoftwareSwsState>();
    sw->inputFormat = inputFormat;
    sw->pixelFormat = resolved.pixelFormat;
    if (inputFormat == kCpuInputNv12) {
        sw->sourceFormat = resolved.bitDepth == 10 ? AV_PIX_FMT_P010LE : AV_PIX_FMT_NV12;
    } else if (inputFormat == kCpuInputYuv444) {
        sw->sourceFormat = resolved.bitDepth == 10 ? AV_PIX_FMT_YUV444P10MSBLE : AV_PIX_FMT_YUV444P;
    } else {
        sw->sourceFormat = AV_PIX_FMT_RGBA;
    }

    if (!InitCpuFramePool(*sw, resolved.pixelFormat, resolved.width, resolved.height)) {
        log_write<kLog>(L"[record] avcodec: cpu frame pool init failed\n");
        return FailStatus(statusOut, kStatusFrameBuffer);
    }

    sw->canDirectCopy = context.width == resolved.width && context.height == resolved.height &&
        sw->sourceFormat == resolved.pixelFormat;
    const bool directCopy = sw->canDirectCopy;
    session.software = std::move(sw);

    int swsFlags = 0;
    if (!directCopy && !EnsureSwsContext(session, &swsFlags)) {
        log_write<kLog>(L"[record] avcodec: sws_getContext failed\n");
        return FailStatus(statusOut, kStatusSwsContext);
    }

    if (!session.frameWriter.Start(session.codecContext, session.packet, false)) {
        return FailStatus(statusOut, session.frameWriter.IsAbandoned() ? kStatusEngineWedged : kStatusCodecAlloc);
    }

    const wchar_t* inputLabel = inputFormat == kCpuInputYuv444
        ? (resolved.bitDepth == 10 ? L"YUV444P10MSB" : L"YUV444")
        : (inputFormat == kCpuInputNv12 ? (resolved.bitDepth == 10 ? L"P010" : L"NV12") : L"RGB");
    const char* filterLabel = directCopy ? "direct" : ScaleFlagsName(swsFlags);
    log_write<kLog>(
        L"[record] avcodec: software recording started, encoder='{}' {}x{} -> {}x{} "
        L"@{}fps ({}bit {}, {} input, filter={}) -> '{}'\n",
        utf8_to_wstr(resolved.encoderName), context.width, context.height, resolved.width, resolved.height, context.fps,
        resolved.bitDepth, utf8_to_wstr(av_get_pix_fmt_name(resolved.pixelFormat)), inputLabel,
        utf8_to_wstr(filterLabel), MuxerOutputPath()
    );
    return true;
}

bool AppendSoftwareRgba(
    EncodeSession& session, const uint8_t* pixels, int width, int height, int rowPitch, int64_t timestampNs,
    bool topDown
) {
    if (!session.software || !pixels) return false;
    const SoftwareSwsState* sw = session.software.get();
    if (width <= 0 || height <= 0) return false;
    if (sw->inputFormat != kCpuInputRgba) return false;
    if (width != session.sourceWidth || height != session.sourceHeight || rowPitch < width * 4) {
        return false;
    }

    if (topDown && sw->canDirectCopy) {
        const uint8_t* srcPlanes[3] = {pixels, nullptr, nullptr};
        const int srcStrides[3] = {rowPitch, 0, 0};
        const int byteWidths[3] = {width * 4, 0, 0};
        const int heights[3] = {height, 0, 0};
        return SubmitDirectPlanes(session, srcPlanes, srcStrides, byteWidths, heights, 1, timestampNs);
    }

    const uint8_t* sourceRows[4] = {
        topDown ? pixels : pixels + static_cast<size_t>(height - 1) * static_cast<size_t>(rowPitch), nullptr, nullptr,
        nullptr
    };
    const int sourceStride[4] = {topDown ? rowPitch : -rowPitch, 0, 0, 0};
    return SubmitSwsFrame(session, sourceRows, sourceStride, timestampNs, L"software");
}

bool AppendSoftwareSemiPlanar(
    EncodeSession& session, const uint8_t* pixels, int width, int height, int bitDepth, int64_t timestampNs,
    bool topDown
) {
    if (!session.software || !pixels) return false;
    const SoftwareSwsState* sw = session.software.get();
    if (width <= 0 || height < 2) return false;
    if (sw->inputFormat != kCpuInputNv12 || width != session.sourceWidth || height != session.sourceHeight ||
        bitDepth != session.bitDepth) {
        return false;
    }

    const size_t bytesPerChannel = bitDepth == 10 ? 2 : 1;
    const int stride = static_cast<int>(width * bytesPerChannel);
    const size_t yBytes = static_cast<size_t>(stride) * static_cast<size_t>(height);
    const uint8_t* yPlane = pixels;
    const uint8_t* uvPlane = pixels + yBytes;

    if (topDown && sw->canDirectCopy) {
        const uint8_t* srcPlanes[3] = {yPlane, uvPlane, nullptr};
        const int srcStrides[3] = {stride, stride, 0};
        const int byteWidths[3] = {stride, stride, 0};
        const int heights[3] = {height, height / 2, 0};
        return SubmitDirectPlanes(session, srcPlanes, srcStrides, byteWidths, heights, 2, timestampNs);
    }

    const uint8_t* sourceRows[4] = {
        topDown ? yPlane : yPlane + static_cast<size_t>(height - 1) * static_cast<size_t>(stride),
        topDown ? uvPlane : uvPlane + static_cast<size_t>(height / 2 - 1) * static_cast<size_t>(stride), nullptr,
        nullptr
    };
    const int sourceStride[4] = {topDown ? stride : -stride, topDown ? stride : -stride, 0, 0};
    return SubmitSwsFrame(
        session, sourceRows, sourceStride, timestampNs, bitDepth == 10 ? L"P010 input" : L"NV12 input"
    );
}

bool AppendSoftwareYuv444(
    EncodeSession& session, const uint8_t* pixels, int width, int height, int bitDepth, int64_t timestampNs,
    bool topDown
) {
    if (!session.software || !pixels) return false;
    const SoftwareSwsState* sw = session.software.get();
    if (width <= 0 || height <= 0) return false;
    if (sw->inputFormat != kCpuInputYuv444 || width != session.sourceWidth || height != session.sourceHeight ||
        bitDepth != session.bitDepth) {
        return false;
    }

    const size_t bytesPerSample = bitDepth == 10 ? 2 : 1;
    const int stride = static_cast<int>(width * bytesPerSample);
    const size_t planeBytes = static_cast<size_t>(stride) * static_cast<size_t>(height);
    const uint8_t* yPlane = pixels;
    const uint8_t* uPlane = pixels + planeBytes;
    const uint8_t* vPlane = pixels + planeBytes * 2;

    if (topDown && sw->canDirectCopy) {
        const uint8_t* srcPlanes[3] = {yPlane, uPlane, vPlane};
        const int srcStrides[3] = {stride, stride, stride};
        const int byteWidths[3] = {stride, stride, stride};
        const int heights[3] = {height, height, height};
        return SubmitDirectPlanes(session, srcPlanes, srcStrides, byteWidths, heights, 3, timestampNs);
    }

    const size_t lastRowOffset = static_cast<size_t>(height - 1) * static_cast<size_t>(stride);
    const uint8_t* sourceRows[4] = {
        topDown ? yPlane : yPlane + lastRowOffset,
        topDown ? uPlane : uPlane + lastRowOffset,
        topDown ? vPlane : vPlane + lastRowOffset,
        nullptr,
    };
    const int signedStride = topDown ? stride : -stride;
    const int sourceStride[4] = {signedStride, signedStride, signedStride, 0};
    return SubmitSwsFrame(session, sourceRows, sourceStride, timestampNs, L"YUV444 input");
}

} // namespace record::encode
