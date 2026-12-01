/**
 * @file encoder_probe.cpp
 * @brief Enumerates and probes usable FFmpeg video encoders filtered by codec family and DXGI vendor.
 *
 * Key Mechanisms:
 * - Filters out unsupported codec families via format_policy::IsSupportedCodecFamily before opening codecs.
 * - Matches hardware encoder suffixes against the active D3D11 adapter VendorId to avoid loading wrong-vendor drivers.
 */
#include "recorder/engine/probe/encoder_probe.hpp"
#include "recorder/engine/encode/ffmpeg/avlog.hpp"
#include "recorder/engine/encode/ffmpeg/ffmpeg_loader.hpp"
#include "recorder/engine/encode/policy/format_policy.hpp"

#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <wrl/client.h>

extern "C" {
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_d3d11va.h>
}

#include <string_view>
#include <utility>

namespace record::encode {

namespace {

// ==================== Constants & Helpers ====================

constexpr int32_t kPixFmt420p = kPixelFormat420p;
constexpr int32_t kPixFmt422p = kPixelFormat422p;
constexpr int32_t kPixFmt444p = kPixelFormat444p;
constexpr int32_t kPixFmt420p10 = kPixelFormat420p10;
constexpr int32_t kPixFmt422p10 = kPixelFormat422p10;
constexpr int32_t kPixFmt444p10 = kPixelFormat444p10;

constexpr int kProbeWidth = 256;
constexpr int kProbeHeight = 256;

constexpr UINT kVendorNvidia = 0x10DE;
constexpr UINT kVendorAmd = 0x1002;
constexpr UINT kVendorIntel = 0x8086;

UINT QueryD3d11VendorId(const ProbeInputs& inputs) {
    AVBufferRef* framesRef = inputs.nv12Frames ? inputs.nv12Frames : inputs.p010Frames;
    if (!framesRef || !framesRef->data) return 0;

    const auto* framesCtx = reinterpret_cast<const AVHWFramesContext*>(framesRef->data);
    const AVHWDeviceContext* deviceCtx = framesCtx ? framesCtx->device_ctx : nullptr;
    if (!deviceCtx || deviceCtx->type != AV_HWDEVICE_TYPE_D3D11VA || !deviceCtx->hwctx) {
        return 0;
    }

    const auto* d3d11Ctx = static_cast<const AVD3D11VADeviceContext*>(deviceCtx->hwctx);
    if (!d3d11Ctx || !d3d11Ctx->device) return 0;

    Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDevice;
    if (FAILED(d3d11Ctx->device->QueryInterface(IID_PPV_ARGS(&dxgiDevice))) || !dxgiDevice) {
        return 0;
    }
    Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
    if (FAILED(dxgiDevice->GetAdapter(&adapter)) || !adapter) return 0;

    DXGI_ADAPTER_DESC desc{};
    if (FAILED(adapter->GetDesc(&desc))) return 0;
    return desc.VendorId;
}

bool VendorMatchesEncoder(UINT vendorId, std::string_view name) {
    if (vendorId == 0) return true;
    if (name.ends_with("_nvenc")) return vendorId == kVendorNvidia;
    if (name.ends_with("_amf")) return vendorId == kVendorAmd;
    if (name.ends_with("_qsv")) return vendorId == kVendorIntel;
    return true;
}

} // namespace

// ==================== Public API ====================

int32_t PixelFormatBit(AVPixelFormat format) {
    switch (format) {
    case AV_PIX_FMT_YUV420P:
        return kPixFmt420p;
    case AV_PIX_FMT_YUV422P:
        return kPixFmt422p;
    case AV_PIX_FMT_YUV444P:
        return kPixFmt444p;
    case AV_PIX_FMT_YUV422P10LE:
        return kPixFmt422p10;
    // Encoders report 16-bit container variants (e.g. NVENC yuv444p16le, p010le) for 10-bit modes.
    case AV_PIX_FMT_YUV444P10LE:
    case AV_PIX_FMT_YUV444P16LE:
    case AV_PIX_FMT_YUV444P10MSBLE:
        return kPixFmt444p10;
    case AV_PIX_FMT_YUV420P10LE:
    case AV_PIX_FMT_YUV420P16LE:
    case AV_PIX_FMT_P010LE:
        return kPixFmt420p10;
    default:
        return 0;
    }
}

bool SupportsD3d11HwFrames(const AVCodec* codec) {
    if (!codec) return false;
    for (int i = 0;; ++i) {
        const AVCodecHWConfig* config = avcodec_get_hw_config(codec, i);
        if (!config) return false;
        if (config->pix_fmt == AV_PIX_FMT_D3D11 && (config->methods & AV_CODEC_HW_CONFIG_METHOD_HW_FRAMES_CTX) != 0) {
            return true;
        }
    }
}

void ProbeSoftwareFormatSupport(const AVCodec* codec, EncoderInfo& info) {
    info.supports8Bit = false;
    info.supports10Bit = false;
    info.pixelFormatMask = 0;
    const void* configs = nullptr;
    int numConfigs = 0;
    if (avcodec_get_supported_config(nullptr, codec, AV_CODEC_CONFIG_PIX_FORMAT, 0, &configs, &numConfigs) < 0 ||
        !configs || numConfigs <= 0) {
        return;
    }
    const auto* list = static_cast<const AVPixelFormat*>(configs);
    for (int i = 0; i < numConfigs; ++i) {
        if (list[i] == AV_PIX_FMT_YUV420P)
            info.supports8Bit = true;
        else if (list[i] == AV_PIX_FMT_YUV420P10LE)
            info.supports10Bit = true;
        info.pixelFormatMask |= PixelFormatBit(list[i]);
    }
}

bool ProbeOpen(const AVCodec* codec, AVPixelFormat format, AVBufferRef* framesRef) {
    if (!codec) return false;
    AVCodecContext* ctx = avcodec_alloc_context3(codec);
    if (!ctx) return false;

    ctx->width = kProbeWidth;
    ctx->height = kProbeHeight;
    ctx->pix_fmt = framesRef ? AV_PIX_FMT_D3D11 : format;
    ctx->time_base = AVRational{1, 60};
    ctx->framerate = AVRational{60, 1};
    if (framesRef) {
        ctx->hw_frames_ctx = av_buffer_ref(framesRef);
        if (!ctx->hw_frames_ctx) {
            avcodec_free_context(&ctx);
            return false;
        }
    }

    const bool ok = avcodec_open2(ctx, codec, nullptr) >= 0;
    avcodec_free_context(&ctx);
    return ok;
}

std::vector<EncoderInfo> ProbeAllEncoders(const ProbeInputs& inputs) {
    if (!FfmpegAvailable()) return {};

    std::vector<EncoderInfo> result;
    const avlog::ScopedSuppress suppressLogs;

    const bool d3d11Frames = inputs.nv12Frames != nullptr;
    const UINT activeVendorId = QueryD3d11VendorId(inputs);

    void* iterator = nullptr;
    while (const AVCodec* codec = av_codec_iterate(&iterator)) {
        if (!av_codec_is_encoder(codec) || codec->type != AVMEDIA_TYPE_VIDEO) continue;

        const char* familyName = avcodec_get_name(codec->id);
        const std::string_view family = familyName ? std::string_view{familyName} : std::string_view{};
        if (!IsSupportedCodecFamily(family)) continue;

        // Hardware encoders must accept D3D11 hwframes; *_mf / *_vulkan / *_vaapi / *_d3d12va are skipped.
        const bool isHardware = (codec->capabilities & (AV_CODEC_CAP_HARDWARE | AV_CODEC_CAP_HYBRID)) != 0;
        if (isHardware && !SupportsD3d11HwFrames(codec)) continue;

        const std::string_view codecName = codec->name ? std::string_view{codec->name} : std::string_view{};
        if (isHardware && !VendorMatchesEncoder(activeVendorId, codecName)) continue;

        EncoderInfo info;
        info.name = std::string(codecName);
        info.description = codec->long_name ? codec->long_name : info.name;
        info.family = std::string(family);
        info.hardware = isHardware;

        if (isHardware) {
            if (d3d11Frames) {
                info.supports8Bit = ProbeOpen(codec, AV_PIX_FMT_NV12, inputs.nv12Frames);
                info.supports10Bit = inputs.p010Frames && ProbeOpen(codec, AV_PIX_FMT_P010, inputs.p010Frames);
                // Hardware path feeds NV12/P010 only and must not inherit software pixel-format restrictions.
                info.pixelFormatMask = 0;
            } else {
                EncoderInfo declared;
                ProbeSoftwareFormatSupport(codec, declared);
                const bool has420_10 = (declared.pixelFormatMask & kPixFmt420p10) != 0;
                const bool has444 = (declared.pixelFormatMask & (kPixFmt444p | kPixFmt444p10)) != 0;

                info.supports8Bit =
                    ProbeOpen(codec, AV_PIX_FMT_NV12, nullptr) || ProbeOpen(codec, AV_PIX_FMT_YUV420P, nullptr);
                const bool ok420_10 = has420_10 && ProbeOpen(codec, AV_PIX_FMT_P010, nullptr);
                bool ok444_8 = false;
                bool ok444_10 = false;
                if (inputs.probe444 && has444) {
                    ok444_8 = ProbeOpen(codec, AV_PIX_FMT_YUV444P, nullptr);
                    ok444_10 = ok444_8 && (declared.pixelFormatMask & kPixFmt444p10) != 0 &&
                        ProbeOpen(codec, AV_PIX_FMT_YUV444P16LE, nullptr);
                }
                info.supports10Bit = ok420_10 || ok444_10;
                info.pixelFormatMask = (info.supports8Bit ? kPixFmt420p : 0) | (ok420_10 ? kPixFmt420p10 : 0) |
                    (ok444_8 ? kPixFmt444p : 0) | (ok444_10 ? kPixFmt444p10 : 0);
            }
        } else {
            ProbeSoftwareFormatSupport(codec, info);
        }

        if (!info.supports8Bit && !info.supports10Bit) continue;
        info.cuda444 = inputs.cuda444 && info.hardware && std::string_view{info.name}.ends_with("_nvenc");
        result.push_back(std::move(info));
    }

    return result;
}

} // namespace record::encode
