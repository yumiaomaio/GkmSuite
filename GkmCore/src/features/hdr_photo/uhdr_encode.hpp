#pragma once

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <vector>

#include "core/util/log.hpp"
#include "features/hdr_photo/encode.hpp"
#include "features/hdr_photo/uhdr_loader.hpp"

namespace HdrPhoto::Encode {

struct UltraHdrOptions {
    bool monoGainMap = false;
    int gainmapScale = 1;
    int quality = 95;
    float maxContentBoost = 16.0f;
    bool verify = true;
};

namespace detail {

inline std::wstring WidenAscii(const char* text) {
    std::wstring out;
    if (!text) return out;
    for (; *text; ++text) {
        out.push_back(static_cast<unsigned char>(*text));
    }
    return out;
}

inline bool UhdrFailed(const uhdr_error_info_t& status, const char* step) {
    if (status.error_code == UHDR_CODEC_OK) return false;
    if (status.has_detail) {
        log_write<kLog>(L"[hdr_photo] uhdr_{} failed: code={} detail={}\n", WidenAscii(step),
                        static_cast<int>(status.error_code), WidenAscii(status.detail));
    } else {
        log_write<kLog>(L"[hdr_photo] uhdr_{} failed: code={}\n", WidenAscii(step),
                        static_cast<int>(status.error_code));
    }
    return true;
}

inline uint8_t LinearToSrgb8(float linear) {
    const float v = std::clamp(linear, 0.0f, 1.0f);
    const float s = (v <= 0.0031308f) ? v * 12.92f : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f;
    return static_cast<uint8_t>(std::clamp(std::lround(s * 255.0f), 0L, 255L));
}

}  // namespace detail

inline bool WriteUltraHdrJpeg(const std::filesystem::path& outPath, int width, int height,
                              const uint16_t* halfRgbaBottomUp,
                              const UltraHdrOptions& options = {}) {
    if (!ValidateImageBuffer(outPath, width, height, halfRgbaBottomUp)) return false;
    if (!Uhdr::Ready()) {
        log_write<kLog>(L"[hdr_photo] Ultra HDR skipped: uhdr.dll unavailable\n");
        return false;
    }

    const Uhdr::Api api = Uhdr::Get();
    const size_t pixelCount = static_cast<size_t>(width) * static_cast<size_t>(height);

    // Flip bottom-up ARGBHalf to top-down for libultrahdr and author sRGB SDR base in one pass.
    std::vector<uint16_t> hdrTopDown(pixelCount * 4);
    std::vector<uint8_t> sdrRgba(pixelCount * 4, 255);
    for (int y = 0; y < height; ++y) {
        const uint16_t* src = halfRgbaBottomUp + static_cast<size_t>(height - 1 - y) * width * 4;
        uint16_t* dst = hdrTopDown.data() + static_cast<size_t>(y) * width * 4;
        std::memcpy(dst, src, static_cast<size_t>(width) * 4 * sizeof(uint16_t));
        for (int x = 0; x < width; ++x) {
            const size_t dstIndex = (static_cast<size_t>(y) * width + x) * 4;
            for (int c = 0; c < 3; ++c) {
                sdrRgba[dstIndex + c] = detail::LinearToSrgb8(SafePositiveHalf(dst[x * 4 + c]));
            }
        }
    }

    uhdr_codec_private_t* encoder = api.create_encoder();
    if (!encoder) {
        log_write<kLog>(L"[hdr_photo] Ultra HDR failed: encoder allocation\n");
        return false;
    }
    struct Releaser {
        const Uhdr::Api& api;
        uhdr_codec_private_t* encoder;
        ~Releaser() {
            if (encoder) api.release_encoder(encoder);
        }
    } releaser{api, encoder};

    uhdr_raw_image_t hdrIntent{};
    hdrIntent.fmt = UHDR_IMG_FMT_64bppRGBAHalfFloat;
    hdrIntent.cg = UHDR_CG_BT_709;
    hdrIntent.ct = UHDR_CT_LINEAR;
    hdrIntent.range = UHDR_CR_FULL_RANGE;
    hdrIntent.w = static_cast<unsigned>(width);
    hdrIntent.h = static_cast<unsigned>(height);
    hdrIntent.planes[0] = hdrTopDown.data();
    hdrIntent.stride[0] = static_cast<unsigned>(width);

    uhdr_raw_image_t sdrIntent{};
    sdrIntent.fmt = UHDR_IMG_FMT_32bppRGBA8888;
    sdrIntent.cg = UHDR_CG_BT_709;
    sdrIntent.ct = UHDR_CT_SRGB;
    sdrIntent.range = UHDR_CR_FULL_RANGE;
    sdrIntent.w = static_cast<unsigned>(width);
    sdrIntent.h = static_cast<unsigned>(height);
    sdrIntent.planes[0] = sdrRgba.data();
    sdrIntent.stride[0] = static_cast<unsigned>(width);

    if (detail::UhdrFailed(api.set_raw_image(encoder, &hdrIntent, UHDR_HDR_IMG), "set_hdr_image") ||
        detail::UhdrFailed(api.set_raw_image(encoder, &sdrIntent, UHDR_SDR_IMG), "set_sdr_image")) {
        return false;
    }

    api.set_quality(encoder, options.quality, UHDR_BASE_IMG);
    api.set_quality(encoder, options.quality, UHDR_GAIN_MAP_IMG);
    api.set_gainmap_scale_factor(encoder, std::clamp(options.gainmapScale, 1, 128));
    api.set_multi_channel_gainmap(encoder, options.monoGainMap ? 0 : 1);
    api.set_min_max_content_boost(encoder, 1.0f, options.maxContentBoost);
    api.set_output_format(encoder, UHDR_CODEC_JPG);

    if (detail::UhdrFailed(api.encode(encoder), "encode")) return false;

    const uhdr_compressed_image_t* stream = api.get_encoded_stream(encoder);
    if (!stream || !stream->data || stream->data_sz == 0) {
        log_write<kLog>(L"[hdr_photo] Ultra HDR failed: empty stream\n");
        return false;
    }

    if (options.verify && api.is_uhdr_image) {
        const bool valid = api.is_uhdr_image(stream->data, static_cast<int>(stream->data_sz)) != 0;
        if (!valid) {
            log_write<kLog>(L"[hdr_photo] Ultra HDR stream check: not recognised ({} bytes)\n", stream->data_sz);
        } else {
            log_write<kLog && kVerboseLog>(L"[hdr_photo] Ultra HDR stream check: ok ({} bytes)\n", stream->data_sz);
        }
    }

    return WriteBytesToFile(outPath, stream->data, stream->data_sz);
}

}  // namespace HdrPhoto::Encode
