#pragma once

#include "recorder/engine/session.hpp"
#include "recorder/engine/gpu/convert.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/frame.h>
#include <libavutil/pixfmt.h>
#include <libswscale/swscale.h>
}

namespace record::encode {

struct ColorProfile {
    bool hdr = false;
    bool limitedRange = false;
    float paperWhiteNits = kHdrPaperWhiteDefault;
    float maxNits = kHdrMaxNitsDefault;
    bool rollOff = true;
    bool clli = false;

    static ColorProfile FromSettings(const EncoderSettings& settings);

    [[nodiscard]] AVColorRange AvColorRange() const;
    [[nodiscard]] AVColorSpace AvColorSpace() const;
    [[nodiscard]] AVColorPrimaries AvColorPrimaries() const;
    [[nodiscard]] AVColorTransferCharacteristic AvColorTrc() const;
    [[nodiscard]] gpu::ConvertOptions ToConvertOptions() const;

    void ApplyToCodecContext(AVCodecContext* ctx) const;
    void ApplyToFrame(
        AVFrame* frame, bool attachHdrSideData, AVChromaLocation chromaLocation = AVCHROMA_LOC_UNSPECIFIED
    ) const;
    void ApplyToSwsContext(SwsContext* sws, bool srcFullRange, bool dstFullRange) const;
};

} // namespace record::encode
