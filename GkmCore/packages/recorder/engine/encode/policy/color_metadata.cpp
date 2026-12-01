/**
 * @file color_metadata.cpp
 * @brief Unified SDR BT.709 and HDR10 BT.2020 PQ color metadata for codecs, frames, swscale, and GPU passes.
 *
 * Key Mechanisms:
 * - Builds one ColorProfile from EncoderSettings to eliminate duplicated BT.709/BT.2020 ternaries.
 * - Attaches SMPTE ST 2086 mastering display and optional Content Light Level metadata on HDR10 streams.
 */
#include "recorder/engine/encode/policy/color_metadata.hpp"

#include <algorithm>
#include <cmath>

extern "C" {
#include <libavutil/mastering_display_metadata.h>
#include <libavutil/mem.h>
}

namespace record::encode {

namespace {

// ==================== HDR10 Metadata Helpers ====================

void FillMasteringDisplay(AVMasteringDisplayMetadata* mdcv, const ColorProfile& profile) {
    // SMPTE ST 2086 / ITU-R BT.2020 chromaticities in 0.00002 units (R, G, B order).
    mdcv->display_primaries[0][0] = AVRational{35400, 50000};
    mdcv->display_primaries[0][1] = AVRational{14600, 50000};
    mdcv->display_primaries[1][0] = AVRational{8500, 50000};
    mdcv->display_primaries[1][1] = AVRational{39850, 50000};
    mdcv->display_primaries[2][0] = AVRational{6550, 50000};
    mdcv->display_primaries[2][1] = AVRational{2300, 50000};
    mdcv->white_point[0] = AVRational{15635, 50000};
    mdcv->white_point[1] = AVRational{16450, 50000};
    mdcv->min_luminance = AVRational{1, 10000};
    const float effectiveMax = profile.rollOff ? profile.maxNits : kHdrMaxNitsMax;
    const int maxNits = std::max(1, static_cast<int>(std::lround(effectiveMax)));
    mdcv->max_luminance = AVRational{maxNits, 1};
    mdcv->has_primaries = 1;
    mdcv->has_luminance = 1;
}

void FillContentLightLevel(AVContentLightMetadata* clli, const ColorProfile& profile) {
    const float effectiveMax = profile.rollOff ? profile.maxNits : kHdrMaxNitsMax;
    const long maxCll = std::max(1L, std::lround(effectiveMax));
    const long maxFall = std::clamp(std::lround(profile.paperWhiteNits), 1L, maxCll);
    clli->MaxCLL = static_cast<unsigned>(maxCll);
    clli->MaxFALL = static_cast<unsigned>(maxFall);
}

} // namespace

// ==================== Public API ====================

ColorProfile ColorProfile::FromSettings(const EncoderSettings& settings) {
    return {
        .hdr = settings.hdr,
        .limitedRange = ResolveLimitedRange(settings.colorRange, settings.hdr),
        .paperWhiteNits = settings.hdrPaperWhiteNits > 0.0f ? settings.hdrPaperWhiteNits : kHdrPaperWhiteDefault,
        .maxNits = settings.hdrMaxNits > 0.0f ? settings.hdrMaxNits : kHdrMaxNitsDefault,
        .rollOff = settings.hdrRollOff,
        .clli = settings.hdrClli,
    };
}

AVColorRange ColorProfile::AvColorRange() const {
    return limitedRange ? AVCOL_RANGE_MPEG : AVCOL_RANGE_JPEG;
}

AVColorSpace ColorProfile::AvColorSpace() const {
    return hdr ? AVCOL_SPC_BT2020_NCL : AVCOL_SPC_BT709;
}

AVColorPrimaries ColorProfile::AvColorPrimaries() const {
    return hdr ? AVCOL_PRI_BT2020 : AVCOL_PRI_BT709;
}

AVColorTransferCharacteristic ColorProfile::AvColorTrc() const {
    return hdr ? AVCOL_TRC_SMPTE2084 : AVCOL_TRC_BT709;
}

gpu::ConvertOptions ColorProfile::ToConvertOptions() const {
    return {
        .hdr = hdr,
        .limitedRange = limitedRange,
        .hdrPaperWhiteNits = paperWhiteNits,
        .hdrMaxNits = maxNits,
        .hdrRollOff = rollOff,
    };
}

void ColorProfile::ApplyToCodecContext(AVCodecContext* ctx) const {
    if (!ctx) return;
    ctx->color_range = AvColorRange();
    ctx->colorspace = AvColorSpace();
    ctx->color_primaries = AvColorPrimaries();
    ctx->color_trc = AvColorTrc();
    if (!hdr) return;

    size_t mdcvSize = 0;
    if (AVMasteringDisplayMetadata* mdcv = av_mastering_display_metadata_alloc_size(&mdcvSize)) {
        FillMasteringDisplay(mdcv, *this);
        if (!av_packet_side_data_add(
                &ctx->coded_side_data, &ctx->nb_coded_side_data, AV_PKT_DATA_MASTERING_DISPLAY_METADATA, mdcv, mdcvSize,
                0
            )) {
            av_free(mdcv);
        }
    }

    if (clli) {
        size_t clliSize = 0;
        if (AVContentLightMetadata* clliData = av_content_light_metadata_alloc(&clliSize)) {
            FillContentLightLevel(clliData, *this);
            if (!av_packet_side_data_add(
                    &ctx->coded_side_data, &ctx->nb_coded_side_data, AV_PKT_DATA_CONTENT_LIGHT_LEVEL, clliData,
                    clliSize, 0
                )) {
                av_free(clliData);
            }
        }
    }
}

void ColorProfile::ApplyToFrame(AVFrame* frame, bool attachHdrSideData, AVChromaLocation chromaLocation) const {
    if (!frame) return;
    frame->color_range = AvColorRange();
    frame->colorspace = AvColorSpace();
    frame->color_primaries = AvColorPrimaries();
    frame->color_trc = AvColorTrc();
    if (chromaLocation != AVCHROMA_LOC_UNSPECIFIED) {
        frame->chroma_location = chromaLocation;
    }

    if (!hdr || !attachHdrSideData) return;
    if (auto* mdcv = av_mastering_display_metadata_create_side_data(frame)) {
        FillMasteringDisplay(mdcv, *this);
    }
    if (clli) {
        if (auto* clliData = av_content_light_metadata_create_side_data(frame)) {
            FillContentLightLevel(clliData, *this);
        }
    }
}

void ColorProfile::ApplyToSwsContext(SwsContext* sws, bool srcFullRange, bool dstFullRange) const {
    if (!sws) return;
    const int* coefficients = sws_getCoefficients(hdr ? SWS_CS_BT2020 : SWS_CS_ITU709);
    sws_setColorspaceDetails(
        sws, coefficients, srcFullRange ? 1 : 0, coefficients, dstFullRange ? 1 : 0, 0, 1 << 16, 1 << 16
    );
}

} // namespace record::encode
