/**
 * @file session.cpp
 * @brief Top-level recording session lifecycle, GPU/CPU path selection, and readback ring draining.
 *
 * Key Mechanisms:
 * - Wraps each frame in a single FrameGpuScope so Scale + Convert + Copy share one D3D11 lock and state save.
 * - Pre-scales CPU-encoded frames on GPU to the planned output dimensions and feeds them through a 3-slot
 *   ReadbackRing with flipY=true (SemiPlanar/Yuv444) so avcodec takes the top-down direct fast path.
 * - Drains all in-flight ReadbackRing slots before StopSession so trailing frames are never dropped.
 */
#include "recorder/engine/session.hpp"

#include "../common/util/log.hpp"
#include "recorder/engine/encode/avcodec.hpp"
#include "recorder/engine/encode/policy/color_metadata.hpp"
#include "recorder/engine/encode/ffmpeg/ffmpeg_loader.hpp"
#include "recorder/engine/encode/policy/format_policy.hpp"
#include "recorder/engine/encode/muxer.hpp"
#include "recorder/engine/probe/probe_runner.hpp"
#include "recorder/engine/gpu/d3d11_resources.hpp"
#include "recorder/engine/gpu/d3d11_state.hpp"
#include "recorder/engine/gpu/readback_ring.hpp"
#include "recorder/engine/gpu/scale.hpp"

#include <windows.h>
#include <d3d11.h>

#include <mutex>
#include <optional>
#include <utility>

namespace record {
namespace {

// ==================== Constants & Internal State ====================

constexpr bool kLog = true;

enum class Mode : uint8_t { None, Hardware, CpuNv12, CpuYuv444, CpuRgba };

Mode activeMode = Mode::None;
int activeBitDepth = 8;
int activeTargetWidth = 0;
int activeTargetHeight = 0;
bool activeUseGpuScale = false;
bool activeHighPrecisionSdr = false;
int64_t appendedFrames = 0;
gpu::ReadbackRing readbackRing;
std::mutex lastEncodeErrorMutex;
EncodeError lastEncodeError = {};

// ==================== Helpers ====================

const wchar_t* ModeName(Mode mode) {
    switch (mode) {
    case Mode::Hardware:
        return L"gpu";
    case Mode::CpuNv12:
        return activeBitDepth == 10 ? L"p010" : L"nv12";
    case Mode::CpuYuv444:
        return L"yuv444";
    case Mode::CpuRgba:
        return L"rgba";
    case Mode::None:
        break;
    }
    return L"none";
}

// Native Unity textures may already be released; guard GetDesc so validation fails instead of faulting.
bool TryReadTextureDesc(void* nativeTexture, D3D11_TEXTURE2D_DESC& desc) {
    __try {
        static_cast<ID3D11Texture2D*>(nativeTexture)->GetDesc(&desc);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void ReleaseBuffers() {
    readbackRing.Reset();
    activeBitDepth = 8;
    activeTargetWidth = 0;
    activeTargetHeight = 0;
    activeUseGpuScale = false;
    activeHighPrecisionSdr = false;
    gpu::ReleaseSessionResources();
}

bool SubmitCompletedCpuFrame(const gpu::CompletedFrame& frame) {
    switch (activeMode) {
    case Mode::CpuNv12:
        return encode::AppendSemiPlanar(
            frame.data.data(), frame.width, frame.height, activeBitDepth, frame.timestampNs, true
        );
    case Mode::CpuYuv444:
        return encode::AppendYuv444(
            frame.data.data(), frame.width, frame.height, activeBitDepth, frame.timestampNs, true
        );
    case Mode::CpuRgba:
        return encode::AppendRgba(
            frame.data.data(), frame.width, frame.height, frame.rowPitch, frame.timestampNs, false
        );
    case Mode::Hardware:
    case Mode::None:
        return false;
    }
    return false;
}

bool DrainCpuReadbackRing() {
    bool allOk = true;
    gpu::CompletedFrame completed;
    while (readbackRing.DrainNext(completed)) {
        if (!SubmitCompletedCpuFrame(completed)) {
            allOk = false;
        }
    }
    return allOk;
}

bool StartCpuEncoder(const StartParams& params, int32_t* statusOut) {
    if (!params.context.sourceTexture) {
        ReleaseBuffers();
        if (statusOut) *statusOut = kStatusNoSource;
        return false;
    }
    if (!encode::FfmpegAvailable()) {
        ReleaseBuffers();
        if (statusOut) *statusOut = kStatusUnavailable;
        return false;
    }

    D3D11_TEXTURE2D_DESC srcDesc{};
    if (!TryReadTextureDesc(params.context.sourceTexture, srcDesc)) {
        ReleaseBuffers();
        if (statusOut) *statusOut = kStatusNoSource;
        return false;
    }

    const encode::CpuReadbackPlan plan = encode::ResolveCpuReadbackPlan(params.settings, params.context.cpuInput);
    if (!plan.validPixelFormat) {
        ReleaseBuffers();
        if (statusOut) *statusOut = kStatusPixelFormat;
        return false;
    }

    int targetWidth = params.context.width;
    int targetHeight = params.context.height;
    if (!encode::ResolveSoftwareOutputSize(params, targetWidth, targetHeight)) {
        targetWidth = params.context.width;
        targetHeight = params.context.height;
    }

    const bool canScaleSource = gpu::IsSupportedSourceTextureFormat(srcDesc.Format, params.settings.hdr) &&
        srcDesc.SampleDesc.Count == 1 && srcDesc.MipLevels == 1 && srcDesc.ArraySize == 1;
    const bool useGpuScale =
        canScaleSource && (targetWidth != params.context.width || targetHeight != params.context.height);
    const int readbackWidth = useGpuScale ? targetWidth : params.context.width;
    const int readbackHeight = useGpuScale ? targetHeight : params.context.height;
    const bool dimsEven = (readbackWidth & 1) == 0 && (readbackHeight & 1) == 0;
    const bool canGpuConvert = plan.tryGpuConvert && canScaleSource && (plan.fullChroma || dimsEven);

    if (!canGpuConvert && plan.requiresGpuConvert) {
        log_write<kLog>(L"[record] HDR/10-bit software conversion requires GPU readback\n");
        ReleaseBuffers();
        if (statusOut) *statusOut = kStatusNoSource;
        return false;
    }

    const gpu::ReadbackKind readbackKind = canGpuConvert
        ? (plan.fullChroma ? gpu::ReadbackKind::Yuv444 : gpu::ReadbackKind::SemiPlanar)
        : gpu::ReadbackKind::Rgba;
    const gpu::ConvertOptions convertOptions = encode::ColorProfile::FromSettings(params.settings).ToConvertOptions();

    const gpu::ReadbackRingConfig ringConfig{
        .kind = readbackKind,
        .bitDepth = plan.bitDepth,
        .width = readbackWidth,
        .height = readbackHeight,
        .flipY = canGpuConvert,
        .options = convertOptions,
        .ringDepth = gpu::ReadbackRing::kRingDepth,
    };
    if (!readbackRing.Configure(ringConfig)) {
        ReleaseBuffers();
        if (statusOut) *statusOut = kStatusNoSource;
        return false;
    }

    const int inputFormat = canGpuConvert ? (plan.fullChroma ? kCpuInputYuv444 : kCpuInputNv12) : kCpuInputRgba;
    if (!canGpuConvert && plan.fullChroma) {
        log_write<kLog>(L"[record] {} needs RGBA readback\n", utf8_to_wstr(params.settings.pixelFormat));
    }

    StartParams effectiveParams = params;
    if (useGpuScale) {
        effectiveParams.context.width = readbackWidth;
        effectiveParams.context.height = readbackHeight;
    }

    int32_t status = 0;
    if (!encode::StartSoftwareSession(effectiveParams, inputFormat, &status)) {
        ReleaseBuffers();
        if (statusOut) *statusOut = status;
        return false;
    }

    activeMode = canGpuConvert ? (plan.fullChroma ? Mode::CpuYuv444 : Mode::CpuNv12) : Mode::CpuRgba;
    activeBitDepth = plan.bitDepth;
    activeTargetWidth = readbackWidth;
    activeTargetHeight = readbackHeight;
    activeUseGpuScale = useGpuScale;
    activeHighPrecisionSdr = !params.settings.hdr && plan.bitDepth > 8;
    appendedFrames = 0;
    if (statusOut) *statusOut = 0;
    log_write<kLog>(
        L"[record] recording started: {}x{} -> {}x{} {}fps mode={} hdr={}\n", params.context.width,
        params.context.height, readbackWidth, readbackHeight, params.context.fps, ModeName(activeMode),
        params.settings.hdr
    );
    return true;
}

} // namespace

// ==================== Public API ====================

bool ValidateSourceTexture(void* nativeTexture, int width, int height, bool hdr) {
    if (!nativeTexture || width <= 0 || height <= 0) return false;

    D3D11_TEXTURE2D_DESC desc{};
    if (!TryReadTextureDesc(nativeTexture, desc)) {
        log_write<kLog>(L"[record] source target unreadable (native texture already released)\n");
        return false;
    }
    const bool formatOk = gpu::IsSupportedSourceTextureFormat(desc.Format, hdr);
    const bool supported = formatOk && desc.SampleDesc.Count == 1 && desc.MipLevels == 1 && desc.ArraySize == 1 &&
        desc.Width == static_cast<UINT>(width) && desc.Height == static_cast<UINT>(height);
    log_write<kLog>(
        L"[record] source target: {}x{} dxgiFormat={} hdr={} samples={} mips={} array={}{}\n", desc.Width, desc.Height,
        static_cast<int>(desc.Format), hdr, desc.SampleDesc.Count, desc.MipLevels, desc.ArraySize,
        supported ? L"" : L" (unsupported)"
    );
    if (!supported) {
        log_write<kLog>(
            L"[record] source target mismatch (expected {}), single-sample, single-mip, "
            L"non-array\n",
            hdr ? L"R16G16B16A16_FLOAT/TYPELESS or R11G11B10_FLOAT" : L"R8G8B8A8/B8G8R8A8 or R16G16B16A16_UNORM"
        );
    }
    return supported;
}

std::vector<EncoderInfo> ProbedEncoders() {
    return encode::ProbedEncoders();
}

bool RequestEncoderProbe(ProbeRequest request) {
    return encode::RequestEncoderProbeAsync(std::move(request));
}

void SetEncoderProbeCallback(std::function<void()> callback) {
    encode::SetProbeCompletionCallback(std::move(callback));
}

bool StartRecording(const StartParams& params, int32_t* statusOut) {
    if (activeMode != Mode::None) {
        log_write<kLog>(L"[record] encoder start ignored: a session is already active\n");
        if (statusOut) *statusOut = kStatusNotStarted;
        return false;
    }

    ClearLastEncodeError();

    if (encode::ResolveEncoderKind(params.settings.encoder) == kEncoderCpu) {
        int32_t cpuStatus = 0;
        if (StartCpuEncoder(params, &cpuStatus)) return true;
        log_write<kLog>(
            L"[record] CPU encoder start failed ({} {}), reporting to the frontend\n", cpuStatus,
            StartStatusToString(cpuStatus)
        );
        if (statusOut) *statusOut = cpuStatus;
        return false;
    }

    if (!params.context.sourceTexture) {
        ReleaseBuffers();
        if (statusOut) *statusOut = kStatusNoSource;
        return false;
    }
    if (!encode::FfmpegAvailable()) {
        ReleaseBuffers();
        if (statusOut) *statusOut = kStatusUnavailable;
        return false;
    }

    int32_t hardwareStatus = 0;
    if (encode::StartHardwareSession(params, &hardwareStatus)) {
        activeMode = Mode::Hardware;
        appendedFrames = 0;
        if (statusOut) *statusOut = 0;
        log_write<kLog>(
            L"[record] recording started: {}x{} {}fps mode={}\n", params.context.width, params.context.height,
            params.context.fps, ModeName(activeMode)
        );
        return true;
    }

    ReleaseBuffers();
    log_write<kLog>(
        L"[record] hardware encoder start failed ({} {}), reporting to the frontend\n", hardwareStatus,
        StartStatusToString(hardwareStatus)
    );
    if (statusOut) *statusOut = hardwareStatus;
    return false;
}

bool AppendFrame(void* sourceTexture, int width, int height, int64_t timestampNs) {
    if (!sourceTexture || activeMode == Mode::None) return false;

    gpu::FrameGpuScope frameScope(sourceTexture);
    bool appended;

    if (activeMode == Mode::Hardware) {
        appended = encode::AppendTexture(sourceTexture, timestampNs);
    } else {
        void* effectiveSource = sourceTexture;
        if (activeUseGpuScale) {
            void* scaled = nullptr;
            if (!gpu::ScaleImage(
                    sourceTexture, width, height, activeTargetWidth, activeTargetHeight, &scaled, activeHighPrecisionSdr
                )) {
                return false;
            }
            effectiveSource = scaled;
        }

        std::optional<gpu::CompletedFrame> completed;
        if (!readbackRing.Submit(effectiveSource, timestampNs, completed)) {
            return false;
        }
        appended = !completed.has_value() || SubmitCompletedCpuFrame(*completed);
        if (!appended) {
            log_write<kLog>(L"[record] AppendFrame: CPU encode submit failed (mode={})\n", ModeName(activeMode));
        }
    }

    if (appended) ++appendedFrames;
    return appended;
}

bool StopRecording() {
    if (activeMode == Mode::None) {
        ReleaseBuffers();
        return false;
    }

    bool drainOk = true;
    if (activeMode != Mode::Hardware) {
        drainOk = DrainCpuReadbackRing();
    }

    const std::wstring outputPath = OutputPath();
    const bool ok = encode::StopSession() && drainOk;

    uint64_t bytes = 0;
    WIN32_FILE_ATTRIBUTE_DATA attributes{};
    if (!outputPath.empty() && GetFileAttributesExW(outputPath.c_str(), GetFileExInfoStandard, &attributes)) {
        bytes = (static_cast<uint64_t>(attributes.nFileSizeHigh) << 32) | attributes.nFileSizeLow;
    }
    log_write<kLog>(
        L"[record] recording stopped: backend={} frames={} ok={} bytes={} path='{}'\n", ModeName(activeMode),
        appendedFrames, ok, bytes, outputPath
    );

    activeMode = Mode::None;
    appendedFrames = 0;
    ReleaseBuffers();
    return ok;
}

std::wstring OutputPath() {
    return encode::MuxerOutputPath();
}

std::string_view ActiveConversionMode() {
    switch (activeMode) {
    case Mode::Hardware:
        return "gpu";
    case Mode::CpuNv12:
        return activeBitDepth == 10 ? "p010" : "nv12";
    case Mode::CpuYuv444:
        return "yuv444";
    case Mode::CpuRgba:
        return "rgba";
    case Mode::None:
        break;
    }
    return {};
}

std::string ActivePixelFormatName() {
    return encode::ActivePixelFormatName();
}

std::int64_t BytesWritten() {
    return encode::MuxerBytesWritten();
}

int WriteErrorCount() {
    return encode::MuxerWriteErrors();
}

const wchar_t* StartStatusToString(int32_t status) {
    switch (status) {
    case kStatusSuccess:
        return L"Success";
    case kStatusNotStarted:
        return L"NotStarted";
    case kStatusNoSource:
        return L"NoSource";
    case kStatusNoDevice:
        return L"NoDevice";
    case kStatusNoContext:
        return L"NoContext";
    case kStatusEncoderNotFound:
        return L"EncoderNotFound";
    case kStatusHwDeviceAlloc:
        return L"HwDeviceAlloc";
    case kStatusHwDeviceInit:
        return L"HwDeviceInit";
    case kStatusHwFramesInit:
        return L"HwFramesInit";
    case kStatusOutputContext:
        return L"OutputContext";
    case kStatusCodecOpen:
        return L"CodecOpen";
    case kStatusIoOpen:
        return L"IoOpen";
    case kStatusWriteHeader:
        return L"WriteHeader";
    case kStatusCodecAlloc:
        return L"CodecAlloc";
    case kStatusPixelFormat:
        return L"PixelFormat";
    case kStatusCudaUnavailable:
        return L"CudaUnavailable";
    case kStatusUnavailable:
        return L"Unavailable";
    case kStatusSwsContext:
        return L"SwsContext";
    case kStatusFrameBuffer:
        return L"FrameBuffer";
    case kStatusEngineWedged:
        return L"EngineWedged";
    case kStatusContainerUnsupported:
        return L"ContainerUnsupported";
    default:
        return L"Unknown";
    }
}

EncodeError GetLastEncodeError() {
    std::scoped_lock lock(lastEncodeErrorMutex);
    return lastEncodeError;
}

void SetLastEncodeError(const EncodeError& error) {
    std::scoped_lock lock(lastEncodeErrorMutex);
    lastEncodeError = error;
}

void ClearLastEncodeError() {
    std::scoped_lock lock(lastEncodeErrorMutex);
    lastEncodeError = {};
}

Session::~Session() {
    stop();
}

bool Session::start(const StartParams& params, int32_t* statusOut) {
    if (active_) return false;
    params_ = params;
    stats_ = {};
    active_ = StartRecording(params_, statusOut);
    return active_;
}

bool Session::submit(void* sourceTexture, int64_t ptsNs) {
    if (!active_) return false;
    const bool appended = AppendFrame(sourceTexture, params_.context.width, params_.context.height, ptsNs);
    if (appended) {
        ++stats_.frames;
    } else {
        ++stats_.failures;
    }
    return appended;
}

void Session::stop() {
    if (!active_) return;
    StopRecording();
    active_ = false;
}

SessionStats Session::stats() const {
    SessionStats snapshot = stats_;
    snapshot.writeErrors = WriteErrorCount();
    return snapshot;
}

} // namespace record
