#include "recorder/engine/encode/policy/options.hpp"

#include "recorder/common/util/log.hpp"
#include "recorder/common/record_limits.hpp"

#include <algorithm>
#include <string>
#include <string_view>

extern "C" {
#include <libavutil/dict.h>
}

namespace record::encode {

namespace {

constexpr bool kLog = true;

std::string_view TrimAscii(std::string_view text) {
    const size_t first = text.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos) return {};
    const size_t last = text.find_last_not_of(" \t\r\n");
    return text.substr(first, last - first + 1);
}

bool IsComment(std::string_view segment) {
    return segment.starts_with('#') || segment.starts_with("//");
}

// Setting geometry, pixel format, flags, or color metadata via AVOptions would desynchronize the encoder.
bool IsRecorderOwnedKey(std::string_view key) {
    return key == "video_size" || key == "pixel_format" || key == "time_base" || key == "width" || key == "height" ||
        key == "pix_fmt" || key == "framerate" || key == "flags" || key == "color_range" || key == "colorspace" ||
        key == "color_primaries" || key == "color_trc" || key == "chroma_sample_location";
}

constexpr double kMaxAspectDeviation = 0.01;

} // namespace

void ResolveOutputSize(
    int srcWidth, int srcHeight, int requestedWidth, int requestedHeight, int& outWidth, int& outHeight
) {
    outWidth = srcWidth;
    outHeight = srcHeight;
    if (srcWidth <= 0 || srcHeight <= 0) return;
    if (requestedWidth <= 0 && requestedHeight <= 0) return;

    const double aspect = static_cast<double>(srcWidth) / static_cast<double>(srcHeight);
    int width = requestedWidth;
    int height = requestedHeight;
    if (width > 0 && height <= 0) {
        height = static_cast<int>(std::lround(static_cast<double>(width) / aspect));
    } else if (height > 0 && width <= 0) {
        width = static_cast<int>(std::lround(static_cast<double>(height) * aspect));
    } else {
        const double requestedAspect = static_cast<double>(width) / static_cast<double>(height);
        if (std::abs(requestedAspect / aspect - 1.0) > kMaxAspectDeviation) {
            // Preset pairs are absolute (e.g. 1920x1080 for a 2.35:1 source). Keep the shorter
            // side as the scale target so the frame is scaled, never stretched.
            const int shortSide = std::min(requestedWidth, requestedHeight);
            const double scale = static_cast<double>(shortSide) / static_cast<double>(std::min(srcWidth, srcHeight));
            width = static_cast<int>(std::lround(static_cast<double>(srcWidth) * scale));
            height = static_cast<int>(std::lround(static_cast<double>(srcHeight) * scale));
            log_write<kLog>(
                L"[record] output size {}x{} breaks the source aspect, scaled to {}x{} "
                L"(short side {})\n",
                requestedWidth, requestedHeight, width, height, shortSide
            );
        }
    }

    width &= ~1;
    height &= ~1;
    if (width < record::kOutDimensionMin || height < record::kOutDimensionMin || width > record::kOutDimensionMax ||
        height > record::kOutDimensionMax) {
        log_write<kLog>(
            L"[record] ignoring invalid output size {}x{} (use {}..{}, even values)\n", width, height,
            record::kOutDimensionMin, record::kOutDimensionMax
        );
        return;
    }
    outWidth = width;
    outHeight = height;
}

int ApplyAvOptionsText(const std::string& text, AVDictionary** dictOut) {
    int applied = 0;
    size_t pos = 0;
    while (pos <= text.size()) {
        const size_t separator = text.find_first_of(";\r\n", pos);
        const std::string_view segment = TrimAscii(
            separator == std::string::npos ? std::string_view{text}.substr(pos)
                                           : std::string_view{text}.substr(pos, separator - pos)
        );
        pos = (separator == std::string::npos) ? text.size() + 1 : separator + 1;
        if (segment.empty() || IsComment(segment)) continue;

        const size_t equals = segment.find('=');
        if (equals == std::string_view::npos) continue;
        const std::string_view key = TrimAscii(segment.substr(0, equals));
        const std::string_view value = TrimAscii(segment.substr(equals + 1));
        if (key.empty()) continue;

        if (IsRecorderOwnedKey(key)) {
            log_write<kLog>(
                L"[record] avcodec: '{}' is controlled by the recorder and was ignored "
                L"(use the output size / pixel format / frame rate settings instead)\n",
                record::utf8_to_wstr(key)
            );
            continue;
        }

        if (dictOut) {
            av_dict_set(dictOut, std::string(key).c_str(), std::string(value).c_str(), 0);
        }
        ++applied;
    }

    if (applied > 0) {
        log_write<kLog>(L"[record] avcodec: applied {} option(s) from the caller\n", applied);
    }
    return applied;
}

} // namespace record::encode
