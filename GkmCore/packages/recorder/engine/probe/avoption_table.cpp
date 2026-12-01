/**
 * @file avoption_table.cpp
 * @brief Cached FFmpeg AVOption introspection mapped to protocol-neutral OptionKind descriptors.
 *
 * Key Mechanisms:
 * - Single-Pass Enum Grouping: Traverses av_opt_next once per encoder, indexing AV_OPT_TYPE_CONST
 *   entries by unit in O(N) before attaching them to matching options.
 * - ABI Decoupling: Maps FFmpeg AVOptionType values (including array-flagged variants) to
 *   record::OptionKind and filters non-user-settable or deprecated flags.
 */

#include "recorder/engine/probe/avoption_table.hpp"

#include "recorder/engine/encode/ffmpeg/ffmpeg_loader.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
}

#include <format>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

using record::AvOptionEnumInfo;
using record::AvOptionInfo;
using record::OptionKind;

constexpr int kExcludedFlags = AV_OPT_FLAG_AUDIO_PARAM | AV_OPT_FLAG_SUBTITLE_PARAM | AV_OPT_FLAG_EXPORT |
    AV_OPT_FLAG_READONLY | AV_OPT_FLAG_DEPRECATED;

OptionKind MapOptionKind(AVOptionType type) {
    const auto baseType =
        static_cast<AVOptionType>(static_cast<unsigned>(type) & ~static_cast<unsigned>(AV_OPT_TYPE_FLAG_ARRAY));
    switch (baseType) {
    case AV_OPT_TYPE_DOUBLE:
    case AV_OPT_TYPE_FLOAT:
        return OptionKind::Float;
    case AV_OPT_TYPE_BOOL:
        return OptionKind::Bool;
    case AV_OPT_TYPE_DICT:
        return OptionKind::Dict;
    case AV_OPT_TYPE_STRING:
    case AV_OPT_TYPE_RATIONAL:
    case AV_OPT_TYPE_BINARY:
    case AV_OPT_TYPE_IMAGE_SIZE:
    case AV_OPT_TYPE_PIXEL_FMT:
    case AV_OPT_TYPE_VIDEO_RATE:
    case AV_OPT_TYPE_COLOR:
        return OptionKind::String;
    case AV_OPT_TYPE_INT:
    case AV_OPT_TYPE_INT64:
    case AV_OPT_TYPE_UINT:
    case AV_OPT_TYPE_UINT64:
    case AV_OPT_TYPE_FLAGS:
    case AV_OPT_TYPE_DURATION:
    default:
        return OptionKind::Int;
    }
}

std::string FormatDefault(const AVOption* option) {
    if ((static_cast<unsigned>(option->type) & static_cast<unsigned>(AV_OPT_TYPE_FLAG_ARRAY)) != 0) {
        return (option->default_val.arr && option->default_val.arr->def) ? option->default_val.arr->def : "";
    }

    switch (option->type) {
    case AV_OPT_TYPE_BOOL:
    case AV_OPT_TYPE_INT:
    case AV_OPT_TYPE_INT64:
    case AV_OPT_TYPE_DURATION:
        return std::format("{}", static_cast<long long>(option->default_val.i64));
    case AV_OPT_TYPE_UINT:
    case AV_OPT_TYPE_UINT64:
        return std::format("{}", static_cast<unsigned long long>(option->default_val.i64));
    case AV_OPT_TYPE_FLAGS:
        return std::format("0x{:X}", static_cast<unsigned long long>(option->default_val.i64));
    case AV_OPT_TYPE_DOUBLE:
    case AV_OPT_TYPE_FLOAT:
        return std::format("{:g}", option->default_val.dbl);
    case AV_OPT_TYPE_RATIONAL:
    case AV_OPT_TYPE_VIDEO_RATE:
        return std::format("{}/{}", option->default_val.q.num, option->default_val.q.den);
    case AV_OPT_TYPE_PIXEL_FMT: {
        const char* name = av_get_pix_fmt_name(static_cast<enum AVPixelFormat>(option->default_val.i64));
        return name ? name : "none";
    }
    case AV_OPT_TYPE_STRING:
    case AV_OPT_TYPE_IMAGE_SIZE:
    case AV_OPT_TYPE_COLOR:
        return option->default_val.str ? option->default_val.str : "";
    default:
        return {};
    }
}

bool IsNumeric(AVOptionType type) {
    if ((static_cast<unsigned>(type) & static_cast<unsigned>(AV_OPT_TYPE_FLAG_ARRAY)) != 0) {
        return false;
    }
    switch (type) {
    case AV_OPT_TYPE_INT:
    case AV_OPT_TYPE_INT64:
    case AV_OPT_TYPE_UINT:
    case AV_OPT_TYPE_UINT64:
    case AV_OPT_TYPE_BOOL:
    case AV_OPT_TYPE_FLAGS:
    case AV_OPT_TYPE_DOUBLE:
    case AV_OPT_TYPE_FLOAT:
    case AV_OPT_TYPE_DURATION:
        return true;
    default:
        return false;
    }
}

} // namespace

namespace record::AvOptionCatalog {

const std::vector<AvOptionInfo>* Describe(const char* encoderName) {
    if (!encoderName || !*encoderName) return nullptr;
    if (!record::encode::FfmpegAvailable()) return nullptr;

    static std::mutex mutex;
    static std::unordered_map<std::string, std::vector<AvOptionInfo>> cache;

    std::scoped_lock lock(mutex);
    if (const auto cached = cache.find(encoderName); cached != cache.end()) {
        return &cached->second;
    }

    const AVCodec* codec = avcodec_find_encoder_by_name(encoderName);
    if (!codec || !codec->priv_class) return nullptr;

    std::vector<AvOptionInfo> options;
    std::unordered_map<std::string, std::vector<AvOptionEnumInfo>> enumsByUnit;
    const AVClass* klass = codec->priv_class;

    const AVOption* option = nullptr;
    while ((option = av_opt_next(static_cast<const void*>(&klass), option))) {
        if (option->type == AV_OPT_TYPE_CONST) {
            if (option->unit && *option->unit) {
                enumsByUnit[option->unit].push_back({
                    option->name ? option->name : "",
                    option->default_val.i64,
                    option->help ? option->help : "",
                });
            }
            continue;
        }
        if ((option->flags & AV_OPT_FLAG_ENCODING_PARAM) == 0) continue;
        if ((option->flags & kExcludedFlags) != 0) continue;

        AvOptionInfo info;
        info.name = option->name ? option->name : "";
        info.help = option->help ? option->help : "";
        info.unit = option->unit ? option->unit : "";
        info.kind = MapOptionKind(option->type);
        info.min = option->min;
        info.max = option->max;
        info.hasRange =
            IsNumeric(option->type) && option->min <= option->max && !(option->min == 0.0 && option->max == 0.0);
        info.defaultText = FormatDefault(option);
        options.push_back(std::move(info));
    }

    for (AvOptionInfo& info: options) {
        if (info.unit.empty()) continue;
        if (const auto it = enumsByUnit.find(info.unit); it != enumsByUnit.end()) {
            info.enums = it->second;
        }
    }

    auto [it, inserted] = cache.emplace(encoderName, std::move(options));
    return &it->second;
}

} // namespace record::AvOptionCatalog
