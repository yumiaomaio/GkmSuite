/**
 * @file avcodec.cpp
 * @brief Per-session FFmpeg encoder lifecycle orchestration and backend dispatch.
 *
 * Key Mechanisms:
 * - Owns codec, packet, FrameWriter, and backend state in a per-session EncodeSession instance.
 * - Quarantines abandoned writer sessions via release() so failed starts never wedge subsequent runs.
 * - Dispatches hardware and software submission calls to d3d11_backend, cuda_backend, and software_backend.
 */
#include "recorder/engine/encode/avcodec.hpp"

#include "../../common/util/log.hpp"
#include "recorder/common/record_limits.hpp"
#include "recorder/engine/encode/backends/cuda_backend.hpp"
#include "recorder/engine/encode/backends/d3d11_backend.hpp"
#include "recorder/engine/encode/backends/software_backend.hpp"
#include "recorder/engine/encode/ffmpeg/avlog.hpp"
#include "recorder/engine/encode/ffmpeg/ffmpeg_loader.hpp"
#include "recorder/engine/encode/muxer.hpp"
#include "recorder/engine/encode/policy/color_metadata.hpp"
#include "recorder/engine/encode/policy/format_policy.hpp"
#include "recorder/engine/encode/session_internal.hpp"
#include "recorder/engine/gpu/scale.hpp"

#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

extern "C" {
#include <libavutil/error.h>
#include <libavutil/hwcontext.h>
#include <libavutil/pixdesc.h>
}

using Microsoft::WRL::ComPtr;

namespace record::encode {

namespace {

// ==================== Constants & Internal State ====================

constexpr bool kLog = true;
constexpr double kNanosecondsPerSecond = 1.0e9;
constexpr int kHwFrameAcquireTimeoutMs = 5000;

struct DictGuard {
    AVDictionary* dict = nullptr;
    DictGuard() = default;
    ~DictGuard() {
        if (dict) av_dict_free(&dict);
    }
    DictGuard(const DictGuard&) = delete;
    DictGuard& operator=(const DictGuard&) = delete;
    DictGuard(DictGuard&&) = delete;
    DictGuard& operator=(DictGuard&&) = delete;
};

std::mutex sessionMutex;
std::condition_variable appendDoneCv;
int inFlightAppends = 0;
std::atomic<bool> engineWedged{false};

std::mutex activePixelFormatMutex;
std::string activePixelFormatName;

std::unique_ptr<EncodeSession> activeSession;

void ClearActivePixelFormat() {
    std::scoped_lock lock(activePixelFormatMutex);
    activePixelFormatName.clear();
}

void SetActivePixelFormat(AVPixelFormat reportedPixFmt) {
    std::scoped_lock lock(activePixelFormatMutex);
    if (const char* pixName = av_get_pix_fmt_name(reportedPixFmt)) {
        activePixelFormatName = pixName;
    } else {
        activePixelFormatName.clear();
    }
}

struct ActiveSessionRef {
    EncodeSession* session = nullptr;

    ActiveSessionRef() {
        std::scoped_lock lock(sessionMutex);
        if (!activeSession || activeSession->stopping) return;
        session = activeSession.get();
        ++inFlightAppends;
    }

    ~ActiveSessionRef() {
        if (!session) return;
        bool notify = false;
        {
            std::scoped_lock lock(sessionMutex);
            if (--inFlightAppends == 0) notify = true;
        }
        if (notify) appendDoneCv.notify_all();
    }

    ActiveSessionRef(const ActiveSessionRef&) = delete;
    ActiveSessionRef& operator=(const ActiveSessionRef&) = delete;
    ActiveSessionRef(ActiveSessionRef&&) = delete;
    ActiveSessionRef& operator=(ActiveSessionRef&&) = delete;
};

bool RefuseWhenWedged(int32_t* statusOut) {
    if (!engineWedged.load(std::memory_order_acquire)) return false;
    log_write<kLog>(L"[record] avcodec: refusing to start, a previous writer was abandoned\n");
    return FailStatus(statusOut, kStatusEngineWedged);
}

bool FailInvalidCodecOption(int32_t* statusOut, int32_t errorCode, const std::string& details) {
    SetLastEncodeError({
        .kind = EncodeErrorKind::InvalidOption,
        .statusCode = errorCode,
        .details = details,
    });
    return FailStatus(statusOut, kStatusCodecOpen);
}

} // namespace

// ==================== Shared Session Helpers ====================

EncodeSession::~EncodeSession() {
    frameWriter.Stop();
    ClearActivePixelFormat();

    if (frameWriter.IsAbandoned()) {
        engineWedged.store(true, std::memory_order_release);
        // Detached writer thread still accesses codecContext, packet, muxer, and GPU/SW pools.
        static_cast<void>(d3d11.release());
        static_cast<void>(cuda444.release());
        static_cast<void>(software.release());
        return;
    }

    software.reset();
    if (packet) av_packet_free(&packet);
    if (codecContext) avcodec_free_context(&codecContext);
    if (ownsMuxer) CloseMuxer();
    cuda444.reset();
    d3d11.reset();
}

bool FailStatus(int32_t* statusOut, int32_t status) {
    if (statusOut) *statusOut = status;
    return false;
}

int64_t MakePts(EncodeSession& session, int64_t timestampNs) {
    int64_t pts =
        static_cast<int64_t>(std::llround(static_cast<double>(timestampNs) * session.fps / kNanosecondsPerSecond));
    if (session.hasLastPts && pts <= session.lastPts) pts = session.lastPts + 1;
    session.lastPts = pts;
    session.hasLastPts = true;
    return pts;
}

bool EnqueueEncodedFrame(EncodeSession& session, AVFrame* frame, int64_t timestampNs) {
    const AVChromaLocation chromaLocation =
        session.codecContext ? session.codecContext->chroma_sample_location : AVCHROMA_LOC_UNSPECIFIED;
    session.color.ApplyToFrame(frame, session.framesSubmitted == 0, chromaLocation);
    frame->pts = MakePts(session, timestampNs);
    frame->duration = 1;
    if (!session.frameWriter.Enqueue(frame)) return false;
    ++session.framesSubmitted;
    return true;
}

AVFrame* AcquireHwFrame(EncodeSession& session, AVBufferRef* framesRef, const wchar_t* tag) {
    AVFrame* frame = av_frame_alloc();
    if (!frame) return nullptr;
    int status = av_hwframe_get_buffer(framesRef, frame, 0);
    if (status == AVERROR(EAGAIN)) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(kHwFrameAcquireTimeoutMs);
        while (status == AVERROR(EAGAIN)) {
            if (session.frameWriter.IsFailed() || session.frameWriter.IsStopping()) {
                av_frame_free(&frame);
                return nullptr;
            }
            if (std::chrono::steady_clock::now() >= deadline) {
                log_write<kLog>(
                    L"[record] avcodec: {} frame allocation timed out after {} ms\n", tag, kHwFrameAcquireTimeoutMs
                );
                av_frame_free(&frame);
                return nullptr;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            status = av_hwframe_get_buffer(framesRef, frame, 0);
        }
    }
    if (status < 0) {
        log_write<kLog>(L"[record] avcodec: {} frame allocation failed ({})\n", tag, status);
        av_frame_free(&frame);
        return nullptr;
    }
    return frame;
}

bool ScaleSourceIfNeeded(const EncodeSession& session, void* sourceTexture, void*& conversionSource) {
    conversionSource = sourceTexture;
    if (session.sourceWidth == session.width && session.sourceHeight == session.height) {
        return true;
    }
    const bool highPrecisionSdr = !session.color.hdr && session.bitDepth > 8;
    if (!gpu::ScaleImage(
            sourceTexture, session.sourceWidth, session.sourceHeight, session.width, session.height, &conversionSource,
            highPrecisionSdr
        )) {
        log_write<kLog>(L"[record] avcodec: GPU scaling failed\n");
        return false;
    }
    return true;
}

bool OpenCodecAndMuxer(
    EncodeSession& session, const AVCodec* codec, const char* name, const std::wstring& path,
    const std::string& container, int width, int height, int fps, AVPixelFormat pixFmt, int bitDepth,
    const ColorProfile& color, AVChromaLocation chromaLocation, AVBufferRef* hwFramesRef, AVDictionary** codecOptions,
    int32_t* statusOut, const MuxerOptions& muxerOptions
) {
    if (!IsContainer(container)) {
        log_write<kLog>(L"[record] avcodec: unsupported container '{}' (mp4 / matroska)\n", utf8_to_wstr(container));
        return FailStatus(statusOut, kStatusContainerUnsupported);
    }

    if (!OpenMuxer(path, container, muxerOptions)) {
        return FailStatus(statusOut, kStatusOutputContext);
    }
    session.ownsMuxer = true;

    session.codecContext = avcodec_alloc_context3(codec);
    if (!session.codecContext) {
        log_write<kLog>(L"[record] avcodec: codec context allocation failed\n");
        return FailStatus(statusOut, kStatusCodecAlloc);
    }
    session.codecContext->width = width;
    session.codecContext->height = height;
    session.codecContext->pix_fmt = pixFmt;
    session.codecContext->time_base = AVRational{1, fps};
    session.codecContext->framerate = AVRational{fps, 1};
    color.ApplyToCodecContext(session.codecContext);

    if (chromaLocation != AVCHROMA_LOC_UNSPECIFIED) {
        session.codecContext->chroma_sample_location = chromaLocation;
    }
    if (pixFmt == AV_PIX_FMT_D3D11 || pixFmt == AV_PIX_FMT_CUDA) {
        session.codecContext->hw_frames_ctx = av_buffer_ref(hwFramesRef);
        if (!session.codecContext->hw_frames_ctx) {
            log_write<kLog>(L"[record] avcodec: av_buffer_ref(hw_frames_ctx) failed\n");
            return FailStatus(statusOut, kStatusHwFramesInit);
        }
    }
    if (GlobalHeaderRequired()) session.codecContext->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    if (codecOptions && *codecOptions) {
        for (const char* protectedKey:
             {"flags", "color_range", "colorspace", "color_primaries", "color_trc", "chroma_sample_location"}) {
            av_dict_set(codecOptions, protectedKey, nullptr, 0);
        }
    }

    session.color = color;
    session.encoderName = name;
    std::string openLog;
    int openStatus;
    {
        avlog::Capture capture;
        openStatus = avcodec_open2(session.codecContext, codec, codecOptions);
        openLog = capture.Take();
    }
    std::string unrecognized;
    if (codecOptions && *codecOptions) {
        AVDictionaryEntry* entry = nullptr;
        while ((entry = av_dict_get(*codecOptions, "", entry, AV_DICT_IGNORE_SUFFIX))) {
            log_write<kLog>(
                L"[record] avcodec: unrecognized option '{}={}'\n", utf8_to_wstr(entry->key), utf8_to_wstr(entry->value)
            );
            if (!unrecognized.empty()) unrecognized += ", ";
            unrecognized += std::string(entry->key) + "=" + std::string(entry->value);
        }
        av_dict_free(codecOptions);
    }
    if (openStatus < 0) {
        log_write<kLog>(L"[record] avcodec: avcodec_open2 '{}' failed ({})\n", utf8_to_wstr(name), openStatus);
        std::string details = unrecognized;
        if (!openLog.empty()) details = details.empty() ? openLog : details + "\n" + openLog;
        if (details.empty()) details = name ? name : "";
        return FailInvalidCodecOption(statusOut, openStatus, details);
    }
    if (!openLog.empty()) {
        log_write<kLog>(L"[record] avcodec: open warnings: {}\n", utf8_to_wstr(openLog));
        // libx265 warns on invalid x265-params keys instead of failing open; surface it as an error.
        if (openLog.find("Unknown option") != std::string::npos || openLog.find("Invalid value") != std::string::npos) {
            return FailInvalidCodecOption(statusOut, kStatusCodecOpen, openLog);
        }
    }
    if (!unrecognized.empty()) {
        log_write<kLog>(L"[record] avcodec: unrecognized options rejected: {}\n", utf8_to_wstr(unrecognized));
        return FailInvalidCodecOption(statusOut, kStatusCodecOpen, unrecognized);
    }

    AVPixelFormat reportedPixFmt = session.codecContext->pix_fmt;
    if (hwFramesRef && (reportedPixFmt == AV_PIX_FMT_D3D11 || reportedPixFmt == AV_PIX_FMT_CUDA)) {
        const auto* framesCtx = reinterpret_cast<const AVHWFramesContext*>(hwFramesRef->data);
        if (framesCtx && framesCtx->sw_format != AV_PIX_FMT_NONE) {
            reportedPixFmt = framesCtx->sw_format;
        }
    }
    SetActivePixelFormat(reportedPixFmt);

    bool headerFailed = false;
    if (!OpenOutput(session.codecContext, headerFailed)) {
        return FailStatus(statusOut, headerFailed ? kStatusWriteHeader : kStatusIoOpen);
    }

    session.packet = av_packet_alloc();
    if (!session.packet) {
        log_write<kLog>(L"[record] avcodec: packet allocation failed\n");
        return FailStatus(statusOut, kStatusCodecAlloc);
    }

    session.width = width;
    session.height = height;
    session.fps = fps;
    session.bitDepth = bitDepth;
    session.framesSubmitted = 0;
    session.lastPts = 0;
    session.hasLastPts = false;
    return true;
}

// ==================== Public API ====================

bool StartHardwareSession(const StartParams& params, int32_t* statusOut) {
    if (statusOut) *statusOut = 0;

    std::scoped_lock lock(sessionMutex);
    if (RefuseWhenWedged(statusOut)) return false;

    const auto& settings = params.settings;
    const auto& context = params.context;
    if (!FfmpegAvailable()) return FailStatus(statusOut, kStatusUnavailable);
    if (!context.sourceTexture || context.width <= 0 || context.height <= 0 || context.fps <= 0) {
        return FailStatus(statusOut, kStatusNoSource);
    }
    if (activeSession) {
        log_write<kLog>(L"[record] avcodec: session already active\n");
        return FailStatus(statusOut, kStatusNotStarted);
    }
    if (settings.path.empty()) return FailStatus(statusOut, kStatusNoSource);

    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> deviceContext;
    auto* source = static_cast<ID3D11Texture2D*>(context.sourceTexture);
    source->GetDevice(&device);
    if (!device) return FailStatus(statusOut, kStatusNoDevice);
    device->GetImmediateContext(&deviceContext);
    if (!deviceContext) return FailStatus(statusOut, kStatusNoContext);

    ResolvedEncoderConfig resolved;
    DictGuard codecOptions;
    if (!ResolvePixelFormatAndDimensions(true, params, -1, &codecOptions.dict, resolved, statusOut)) {
        return false;
    }

    auto session = std::make_unique<EncodeSession>();
    session->sourceWidth = context.width;
    session->sourceHeight = context.height;
    session->width = resolved.width;
    session->height = resolved.height;
    session->fps = context.fps;
    session->bitDepth = resolved.bitDepth;

    const std::wstring path = utf8_to_wstr(settings.path);
    const ColorProfile color = ColorProfile::FromSettings(settings);
    const AVPixFmtDescriptor* resolvedDesc = av_pix_fmt_desc_get(resolved.pixelFormat);
    const bool want444 = resolvedDesc && resolvedDesc->log2_chroma_w == 0 && resolvedDesc->log2_chroma_h == 0;
    const bool ok = want444 ? StartCuda444Session(
                                  *session, device.Get(), deviceContext.Get(), resolved, path, settings, context.fps,
                                  color, &codecOptions.dict, context.sourceTexture, statusOut
                              )
                            : StartD3d11Session(
                                  *session, std::move(device), std::move(deviceContext), resolved, path, settings,
                                  context.fps, color, &codecOptions.dict, statusOut
                              );
    if (!ok) return false;

    activeSession = std::move(session);
    return true;
}

bool AppendTexture(void* sourceTexture, int64_t timestampNs) {
    ActiveSessionRef ref;
    EncodeSession* session = ref.session;
    if (!session || !session->codecContext || !sourceTexture) return false;
    if (session->frameWriter.IsFailed() || session->frameWriter.IsStopping()) return false;
    if (session->cuda444) return AppendCudaTexture(*session, sourceTexture, timestampNs);
    if (session->d3d11) return AppendD3d11Texture(*session, sourceTexture, timestampNs);
    return false;
}

bool StartSoftwareSession(const StartParams& params, int inputFormat, int32_t* statusOut) {
    if (statusOut) *statusOut = 0;

    std::scoped_lock lock(sessionMutex);
    if (RefuseWhenWedged(statusOut)) return false;

    const auto& settings = params.settings;
    const auto& context = params.context;
    if (!FfmpegAvailable()) return FailStatus(statusOut, kStatusUnavailable);
    if (activeSession) return FailStatus(statusOut, kStatusNotStarted);
    if (context.width <= 0 || context.height <= 0 || context.fps <= 0) {
        return FailStatus(statusOut, kStatusNoSource);
    }
    if (settings.path.empty()) return FailStatus(statusOut, kStatusNoSource);

    if (inputFormat != kCpuInputNv12 && inputFormat != kCpuInputYuv444) {
        inputFormat = kCpuInputRgba;
    }

    ResolvedEncoderConfig resolved;
    DictGuard codecOptions;
    if (!ResolvePixelFormatAndDimensions(false, params, inputFormat, &codecOptions.dict, resolved, statusOut)) {
        return false;
    }

    auto session = std::make_unique<EncodeSession>();
    session->sourceWidth = context.width;
    session->sourceHeight = context.height;
    session->width = resolved.width;
    session->height = resolved.height;
    session->fps = context.fps;
    session->bitDepth = resolved.bitDepth;

    if (!StartSoftwareBackendSession(*session, params, inputFormat, resolved, &codecOptions.dict, statusOut)) {
        return false;
    }

    activeSession = std::move(session);
    return true;
}

bool AppendRgba(const uint8_t* pixels, int width, int height, int rowPitch, int64_t timestampNs, bool topDown) {
    ActiveSessionRef ref;
    EncodeSession* session = ref.session;
    if (!session) return false;
    return AppendSoftwareRgba(*session, pixels, width, height, rowPitch, timestampNs, topDown);
}

bool AppendSemiPlanar(const uint8_t* pixels, int width, int height, int bitDepth, int64_t timestampNs, bool topDown) {
    ActiveSessionRef ref;
    EncodeSession* session = ref.session;
    if (!session) return false;
    return AppendSoftwareSemiPlanar(*session, pixels, width, height, bitDepth, timestampNs, topDown);
}

bool AppendYuv444(const uint8_t* pixels, int width, int height, int bitDepth, int64_t timestampNs, bool topDown) {
    ActiveSessionRef ref;
    EncodeSession* session = ref.session;
    if (!session) return false;
    return AppendSoftwareYuv444(*session, pixels, width, height, bitDepth, timestampNs, topDown);
}

bool StopSession() {
    EncodeSession* session;
    {
        std::scoped_lock lock(sessionMutex);
        if (!activeSession || activeSession->stopping) return false;
        activeSession->stopping = true;
        session = activeSession.get();
    }

    session->frameWriter.Stop();
    {
        std::unique_lock lock(sessionMutex);
        appendDoneCv.wait(lock, [] { return inFlightAppends == 0; });
    }

    if (session->frameWriter.IsAbandoned()) {
        log_write<kLog>(L"[record] avcodec: writer abandoned, no trailer written\n");
        engineWedged.store(true, std::memory_order_release);
        std::scoped_lock lock(sessionMutex);
        static_cast<void>(activeSession.release());
        ClearActivePixelFormat();
        return false;
    }

    const bool writerFailed = session->frameWriter.IsFailed();
    const bool trailerOk = WriteTrailer();
    const int writeErrors = MuxerWriteErrors();
    log_write<kLog>(
        L"[record] avcodec: recording stopped, frames={} encoder='{}' writerFailed={} "
        L"writeErrors={} trailerOk={}\n",
        session->framesSubmitted, utf8_to_wstr(session->encoderName), writerFailed, writeErrors, trailerOk
    );

    std::unique_ptr<EncodeSession> finished;
    {
        std::scoped_lock lock(sessionMutex);
        finished = std::move(activeSession);
    }
    finished.reset();
    return !writerFailed && writeErrors == 0 && trailerOk;
}

std::string ActivePixelFormatName() {
    std::scoped_lock lock(activePixelFormatMutex);
    return activePixelFormatName;
}

} // namespace record::encode
