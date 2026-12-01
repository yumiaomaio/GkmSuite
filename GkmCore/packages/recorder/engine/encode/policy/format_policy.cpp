/**
 * @file format_policy.cpp
 * @brief Encoder family filtering, pixel-format/dimension policy, and CPU readback planning.
 *
 * Key Mechanisms:
 * - Centralizes codec family allowlist, encoder-kind classification, and pixel-format validation.
 * - Remaps hardware 10-bit 4:4:4 requests to MSB-aligned containers matching CUDA R16_UNORM planes.
 * - Plans CPU readback depth and chroma layout via AVPixFmtDescriptor rather than string sniffing.
 */
#include "recorder/engine/encode/policy/format_policy.hpp"

#include "../../../common/util/log.hpp"
#include "recorder/engine/encode/policy/options.hpp"
#include "recorder/engine/probe/probe_runner.hpp"

extern "C" {
#include <libavutil/pixdesc.h>
}

namespace record::encode {

namespace {

// ==================== Constants & Helpers ====================

constexpr bool kLog = true;

bool Fail(int32_t* statusOut, int32_t status) {
    if (statusOut) *statusOut = status;
    return false;
}

bool RejectInvalidOption(int32_t* statusOut, int32_t status, const std::string& details) {
    SetLastEncodeError({
        .kind = EncodeErrorKind::InvalidOption,
        .statusCode = status,
        .details = details,
    });
    return Fail(statusOut, status);
}

// Unknown supported-format lists are accepted here; avcodec_open2 enforces hardware limits.
bool CodecSupportsPixelFormat(const AVCodec* codec, AVPixelFormat format) {
    const void* configs = nullptr;
    int count = 0;
    if (avcodec_get_supported_config(nullptr, codec, AV_CODEC_CONFIG_PIX_FORMAT, 0, &configs, &count) < 0 || !configs ||
        count <= 0) {
        return true;
    }

    const auto* list = static_cast<const AVPixelFormat*>(configs);
    for (int i = 0; i < count; ++i) {
        if (list[i] == format) return true;
    }
    return false;
}

bool ResolveHardware444Format(const AVCodec* codec, AVPixelFormat requested, int depth, AVPixelFormat& outFormat) {
    if (depth <= 8) {
        if (!CodecSupportsPixelFormat(codec, requested)) return false;
        outFormat = requested;
        return true;
    }

    // CUDA 4:4:4 writes 10-bit MSB-aligned R16_UNORM samples; never pass LSB yuv444p10le.
    if ((requested == AV_PIX_FMT_YUV444P16LE || requested == AV_PIX_FMT_YUV444P10MSBLE) &&
        CodecSupportsPixelFormat(codec, requested)) {
        outFormat = requested;
        return true;
    }
    if (CodecSupportsPixelFormat(codec, AV_PIX_FMT_YUV444P16LE)) {
        outFormat = AV_PIX_FMT_YUV444P16LE;
        return true;
    }
    if (CodecSupportsPixelFormat(codec, AV_PIX_FMT_YUV444P10MSBLE)) {
        outFormat = AV_PIX_FMT_YUV444P10MSBLE;
        return true;
    }
    return false;
}

bool SupportsHardware420(const AVCodec* codec, int depth) {
    if (depth > 8) {
        return CodecSupportsPixelFormat(codec, AV_PIX_FMT_P010LE) ||
            CodecSupportsPixelFormat(codec, AV_PIX_FMT_YUV420P10LE) ||
            CodecSupportsPixelFormat(codec, AV_PIX_FMT_D3D11);
    }
    return CodecSupportsPixelFormat(codec, AV_PIX_FMT_NV12) || CodecSupportsPixelFormat(codec, AV_PIX_FMT_YUV420P) ||
        CodecSupportsPixelFormat(codec, AV_PIX_FMT_D3D11);
}

} // namespace

// ==================== Public API ====================

bool IsSupportedCodecFamily(std::string_view family) {
    return family == "h264" || family == "hevc" || family == "av1" || family == "ffv1";
}

int ResolveEncoderKind(std::string_view name) {
    for (const EncoderInfo& encoder: ProbedEncoders()) {
        if (encoder.name == name) return encoder.hardware ? kEncoderHardware : kEncoderCpu;
    }
    if (name.ends_with("_nvenc") || name.ends_with("_amf") || name.ends_with("_qsv")) {
        return kEncoderHardware;
    }
    return kEncoderCpu;
}

bool ResolveSoftwareOutputSize(const StartParams& params, int& outWidth, int& outHeight) {
    outWidth = 0;
    outHeight = 0;
    if (params.context.width <= 0 || params.context.height <= 0) return false;
    ResolveOutputSize(
        params.context.width, params.context.height, params.settings.outWidth, params.settings.outHeight, outWidth,
        outHeight
    );
    return outWidth > 0 && outHeight > 0 && (outWidth & 1) == 0 && (outHeight & 1) == 0;
}

CpuReadbackPlan ResolveCpuReadbackPlan(const EncoderSettings& settings, int cpuInput) {
    CpuReadbackPlan plan{
        .bitDepth = settings.hdr ? 10 : 8,
        .fullChroma = false,
        .tryGpuConvert = settings.hdr || cpuInput != kCpuInputRgba,
        .requiresGpuConvert = settings.hdr,
        .validPixelFormat = true,
    };
    if (settings.pixelFormat.empty()) return plan;

    const AVPixelFormat requested = av_get_pix_fmt(settings.pixelFormat.c_str());
    const AVPixFmtDescriptor* desc = av_pix_fmt_desc_get(requested);
    if (requested == AV_PIX_FMT_NONE || !desc) {
        plan.validPixelFormat = false;
        plan.tryGpuConvert = false;
        plan.requiresGpuConvert = false;
        return plan;
    }

    const bool isHighBitDepth = desc->comp[0].depth > 8;
    if (isHighBitDepth) {
        plan.bitDepth = 10;
        plan.tryGpuConvert = true;
        plan.requiresGpuConvert = true;
    }

    const bool isPlanarYuv =
        !(desc->flags & AV_PIX_FMT_FLAG_RGB) && (desc->flags & AV_PIX_FMT_FLAG_PLANAR) && desc->nb_components >= 3;
    const bool is420 = isPlanarYuv && desc->log2_chroma_w == 1 && desc->log2_chroma_h == 1;
    plan.fullChroma = isPlanarYuv && !is420;

    if ((desc->flags & AV_PIX_FMT_FLAG_RGB) != 0 && !settings.hdr && !isHighBitDepth) {
        plan.tryGpuConvert = false;
    }
    return plan;
}

bool ResolvePixelFormatAndDimensions(
    bool hardware, const StartParams& params, int inputFormat, AVDictionary** dictOut, ResolvedEncoderConfig& configOut,
    int32_t* statusOut
) {
    const auto& settings = params.settings;
    const auto& context = params.context;

    if (settings.encoder.empty()) {
        log_write<kLog>(L"[record] avcodec: no {} encoder specified\n", hardware ? L"hardware" : L"software");
        return Fail(statusOut, kStatusEncoderNotFound);
    }

    const AVCodec* codec = avcodec_find_encoder_by_name(settings.encoder.c_str());
    if (!codec) {
        log_write<kLog>(
            L"[record] avcodec: encoder '{}' not found in this FFmpeg build\n", utf8_to_wstr(settings.encoder)
        );
        return RejectInvalidOption(statusOut, kStatusEncoderNotFound, "encoder=" + settings.encoder);
    }

    if (settings.hdr && codec->id == AV_CODEC_ID_H264) {
        const std::string detail = "HDR requires 10-bit HEVC or AV1 (H.264 is unsupported)";
        log_write<kLog>(L"[record] avcodec: rejected '{}': {}\n", utf8_to_wstr(settings.encoder), utf8_to_wstr(detail));
        return RejectInvalidOption(statusOut, kStatusPixelFormat, detail);
    }

    int width = 0;
    int height = 0;
    ResolveOutputSize(context.width, context.height, settings.outWidth, settings.outHeight, width, height);
    if (width <= 0 || height <= 0 || (width & 1) || (height & 1)) {
        return RejectInvalidOption(
            statusOut, kStatusNoSource,
            "out_size=" + std::to_string(settings.outWidth) + "x" + std::to_string(settings.outHeight)
        );
    }

    AVPixelFormat chosenFormat = AV_PIX_FMT_YUV420P;
    int chosenDepth = 8;

    if (!settings.pixelFormat.empty()) {
        const AVPixelFormat requested = av_get_pix_fmt(settings.pixelFormat.c_str());
        const AVPixFmtDescriptor* desc = av_pix_fmt_desc_get(requested);
        const bool valid = requested != AV_PIX_FMT_NONE && desc != nullptr;
        const bool planarYuv = valid && !(desc->flags & AV_PIX_FMT_FLAG_RGB) &&
            (desc->flags & AV_PIX_FMT_FLAG_PLANAR) && desc->nb_components >= 3;
        const bool chroma444 = planarYuv && desc->log2_chroma_w == 0 && desc->log2_chroma_h == 0;
        const bool chroma420 = planarYuv && desc->log2_chroma_w == 1 && desc->log2_chroma_h == 1;

        bool reject = false;
        std::string detail = "pixel_format=" + settings.pixelFormat;
        if (!valid) {
            reject = true;
            detail += " (invalid pixel format)";
        } else if (settings.hdr && desc->comp[0].depth < 10) {
            reject = true;
            detail += " (HDR requires a 10-bit pixel format)";
        } else if (!hardware) {
            if (!CodecSupportsPixelFormat(codec, requested)) {
                reject = true;
                detail += " (not supported by " + settings.encoder + ")";
            } else if (inputFormat == kCpuInputNv12 && !chroma420) {
                reject = true;
                detail += " (semi-planar readback only feeds 4:2:0)";
            } else if (inputFormat == kCpuInputYuv444 && !planarYuv) {
                reject = true;
                detail += " (YUV444 readback requires planar YUV)";
            } else if (inputFormat == kCpuInputRgba && desc->comp[0].depth > 8) {
                reject = true;
                detail += " (RGBA readback is 8-bit only)";
            } else {
                chosenFormat = requested;
                chosenDepth = desc->comp[0].depth > 8 ? 10 : 8;
            }
        } else if (chroma444) {
            chosenDepth = desc->comp[0].depth > 8 ? 10 : 8;
            if (!ResolveHardware444Format(codec, requested, desc->comp[0].depth, chosenFormat)) {
                reject = true;
                detail += " (not supported by " + settings.encoder + ")";
            }
        } else if (chroma420) {
            chosenDepth = desc->comp[0].depth > 8 ? 10 : 8;
            if (!SupportsHardware420(codec, desc->comp[0].depth)) {
                reject = true;
                detail += " (not supported by " + settings.encoder + ")";
            } else {
                chosenFormat = chosenDepth == 10 ? AV_PIX_FMT_YUV420P10LE : AV_PIX_FMT_YUV420P;
            }
        } else {
            reject = true;
            detail += " (hardware path supports 4:2:0 or 4:4:4 only)";
        }

        if (reject) {
            log_write<kLog>(
                L"[record] avcodec: rejected {} (input {})\n", utf8_to_wstr(detail),
                inputFormat == kCpuInputYuv444 ? L"YUV444" : (inputFormat == kCpuInputNv12 ? L"semi-planar" : L"RGBA")
            );
            return RejectInvalidOption(statusOut, kStatusPixelFormat, detail);
        }
    } else if (settings.hdr) {
        chosenDepth = 10;
        if (CodecSupportsPixelFormat(codec, AV_PIX_FMT_YUV420P10LE)) {
            chosenFormat = AV_PIX_FMT_YUV420P10LE;
        } else if (
            CodecSupportsPixelFormat(codec, AV_PIX_FMT_P010LE) ||
            (hardware && CodecSupportsPixelFormat(codec, AV_PIX_FMT_D3D11))
        ) {
            chosenFormat = AV_PIX_FMT_P010LE;
        } else {
            return RejectInvalidOption(statusOut, kStatusPixelFormat, "HDR requires a 10-bit capable encoder");
        }
    } else if (hardware) {
        chosenDepth = 8;
        if (CodecSupportsPixelFormat(codec, AV_PIX_FMT_YUV420P) || CodecSupportsPixelFormat(codec, AV_PIX_FMT_NV12) ||
            CodecSupportsPixelFormat(codec, AV_PIX_FMT_D3D11)) {
            chosenFormat = AV_PIX_FMT_YUV420P;
        } else {
            return RejectInvalidOption(statusOut, kStatusPixelFormat, "SDR requires an 8-bit capable encoder");
        }
    } else {
        chosenDepth = 8;
        if (CodecSupportsPixelFormat(codec, AV_PIX_FMT_YUV420P)) {
            chosenFormat = AV_PIX_FMT_YUV420P;
        } else if (inputFormat != kCpuInputYuv444 && CodecSupportsPixelFormat(codec, AV_PIX_FMT_NV12)) {
            chosenFormat = AV_PIX_FMT_NV12;
        } else {
            return RejectInvalidOption(statusOut, kStatusPixelFormat, "SDR requires an 8-bit 4:2:0 capable encoder");
        }
    }

    ApplyAvOptionsText(settings.avOptions, dictOut);

    const std::string_view pixFmtLabel =
        settings.pixelFormat.empty() ? std::string_view{"auto"} : std::string_view{settings.pixelFormat};
    log_write<kLog>(
        L"[record] avcodec: encoder='{}' depth={} pix_fmt={} {}x{} -> {}x{}\n", utf8_to_wstr(settings.encoder),
        chosenDepth, utf8_to_wstr(pixFmtLabel), context.width, context.height, width, height
    );

    configOut.codec = codec;
    configOut.encoderName = settings.encoder;
    configOut.pixelFormat = chosenFormat;
    configOut.bitDepth = chosenDepth;
    configOut.width = width;
    configOut.height = height;
    return true;
}

} // namespace record::encode
