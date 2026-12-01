/**
 * @file protocol.cpp
 * @brief JSON serialization and validation for recorder IPC v6 catalog, state, progress, and RPC payloads.
 *
 * Key Mechanisms:
 * - Converts between wire JSON payloads and typed CatalogResult, StateSnapshot, ProgressSnapshot,
 *   HelloResult, RpcError, and StartRequest structs without throwing on malformed input.
 * - ValidateStartRequest enforces record_limits bounds, HDR 10-bit rules, ioBufferMb ceiling, and
 *   optional probed-catalog compatibility checks using canonical pixel-format capability bits.
 */
#include "recorder/ipc/protocol.hpp"

#include <exception>
#include <limits>

#include "recorder/common/option_kind.hpp"
#include "recorder/common/pixel_format_bits.hpp"
#include "recorder/common/record_limits.hpp"

namespace record_ipc {
namespace {

// ==================== Helpers ====================

using nlohmann::json;

std::string GetString(const json& obj, const char* key, std::string fallback = {}) {
    const auto it = obj.find(key);
    if (it != obj.end() && it->is_string()) return it->get<std::string>();
    return fallback;
}

bool GetBool(const json& obj, const char* key, bool fallback = false) {
    const auto it = obj.find(key);
    if (it != obj.end() && it->is_boolean()) return it->get<bool>();
    return fallback;
}

template<typename IntT> IntT GetInt(const json& obj, const char* key, IntT fallback = 0) {
    const auto it = obj.find(key);
    if (it == obj.end() || !it->is_number_integer()) return fallback;
    if (it->is_number_unsigned()) {
        const auto raw = it->get<std::uint64_t>();
        if (raw > static_cast<std::uint64_t>(std::numeric_limits<IntT>::max())) return fallback;
        return static_cast<IntT>(raw);
    }
    const auto raw = it->get<std::int64_t>();
    if (raw < static_cast<std::int64_t>(std::numeric_limits<IntT>::min()) ||
        raw > static_cast<std::int64_t>(std::numeric_limits<IntT>::max())) {
        return fallback;
    }
    return static_cast<IntT>(raw);
}

template<typename FloatT> FloatT GetFloat(const json& obj, const char* key, FloatT fallback = FloatT{0}) {
    const auto it = obj.find(key);
    if (it != obj.end() && it->is_number()) return it->get<FloatT>();
    return fallback;
}

// -------------------- Catalog Option Serialization --------------------

json OptionsToJson(const std::vector<OptionSpec>& options) {
    json array = json::array();
    for (const OptionSpec& option: options) {
        json enums = json::array();
        for (const EnumSpec& value: option.enums) {
            enums.push_back({{"name", value.name}, {"value", value.value}, {"help", value.help}});
        }
        array.push_back(
            json{
                {"name", option.name},
                {"help", option.help},
                {"unit", option.unit},
                {"kind", record::OptionKindToString(option.kind)},
                {"min", option.min},
                {"max", option.max},
                {"hasRange", option.hasRange},
                {"default", option.defaultText},
                {"enums", std::move(enums)},
            }
        );
    }
    return array;
}

std::vector<OptionSpec> OptionsFromJson(const json& payload) {
    std::vector<OptionSpec> options;
    if (!payload.is_array()) return options;
    try {
        for (const auto& raw: payload) {
            if (!raw.is_object()) continue;
            OptionSpec option;
            option.name = GetString(raw, "name");
            option.help = GetString(raw, "help");
            option.unit = GetString(raw, "unit");
            option.kind = record::OptionKindFromString(GetString(raw, "kind"));
            option.min = GetFloat<double>(raw, "min", 0.0);
            option.max = GetFloat<double>(raw, "max", 0.0);
            option.hasRange = GetBool(raw, "hasRange", false);
            option.defaultText = GetString(raw, "default");
            if (const auto enumsIt = raw.find("enums"); enumsIt != raw.end() && enumsIt->is_array()) {
                for (const auto& entry: *enumsIt) {
                    if (!entry.is_object()) continue;
                    option.enums.push_back({
                        GetString(entry, "name"),
                        GetInt<std::int64_t>(entry, "value", 0),
                        GetString(entry, "help"),
                    });
                }
            }
            options.push_back(std::move(option));
        }
    } catch (const std::exception&) {
        return {};
    }
    return options;
}

// -------------------- Look Snapshot Serialization --------------------

json LookToJson(const LookSnapshot& look) {
    return json{
        {"valid", look.valid},           {"expandMode", look.expandMode},   {"supersample", look.supersample},
        {"sweatLevel", look.sweatLevel}, {"sourceWidth", look.sourceWidth}, {"sourceHeight", look.sourceHeight},
        {"fillAspect", look.fillAspect},
    };
}

LookSnapshot LookFromJson(const json& payload) {
    LookSnapshot look;
    if (!payload.is_object()) return look;
    try {
        look.valid = GetBool(payload, "valid", false);
        look.expandMode = GetInt<int>(payload, "expandMode", -1);
        look.supersample = GetFloat<float>(payload, "supersample", 0.0f);
        look.sweatLevel = GetInt<int>(payload, "sweatLevel", -1);
        look.sourceWidth = GetInt<std::int32_t>(payload, "sourceWidth", 0);
        look.sourceHeight = GetInt<std::int32_t>(payload, "sourceHeight", 0);
        look.fillAspect = GetFloat<float>(payload, "fillAspect", 0.0f);
    } catch (const std::exception&) {
        return {};
    }
    return look;
}

// -------------------- Start Request Validation Helpers --------------------

bool ValidOutputSize(int value) {
    return value == 0 || (value >= record::kOutDimensionMin && value <= record::kOutDimensionMax);
}

const EncoderSpec* FindEncoder(const CatalogSpec& catalog, const std::string& name) {
    for (const EncoderSpec& encoder: catalog.encoders) {
        if (encoder.name == name) return &encoder;
    }
    return nullptr;
}

} // namespace

// ==================== Public API ====================

json ToJson(const EncoderSpec& encoder) {
    return json{
        {"name", encoder.name},
        {"description", encoder.description},
        {"family", encoder.family},
        {"hardware", encoder.hardware},
        {"supports8Bit", encoder.supports8Bit},
        {"supports10Bit", encoder.supports10Bit},
        {"pixelFormatMask", encoder.pixelFormatMask},
        {"cuda444", encoder.cuda444},
        {"options", OptionsToJson(encoder.options)},
    };
}

json ToJson(const CatalogSpec& catalog) {
    json encoders = json::array();
    for (const EncoderSpec& encoder: catalog.encoders) {
        encoders.push_back(ToJson(encoder));
    }
    return json{
        {"encoders", std::move(encoders)},
        {"containers", catalog.containers},
        {"fpsRange", json::array({catalog.minFps, catalog.maxFps})},
    };
}

CatalogSpec CatalogFromJson(const json& payload) {
    CatalogSpec catalog;
    if (!payload.is_object()) return catalog;

    try {
        if (const auto encodersIt = payload.find("encoders"); encodersIt != payload.end() && encodersIt->is_array()) {
            for (const auto& raw: *encodersIt) {
                if (!raw.is_object()) continue;
                EncoderSpec encoder;
                encoder.name = GetString(raw, "name");
                encoder.description = GetString(raw, "description");
                encoder.family = GetString(raw, "family");
                encoder.hardware = GetBool(raw, "hardware", false);
                encoder.supports8Bit = GetBool(raw, "supports8Bit", false);
                encoder.supports10Bit = GetBool(raw, "supports10Bit", false);
                encoder.pixelFormatMask = GetInt<std::uint32_t>(raw, "pixelFormatMask", 0u);
                encoder.cuda444 = GetBool(raw, "cuda444", false);
                if (const auto optsIt = raw.find("options"); optsIt != raw.end() && optsIt->is_array()) {
                    encoder.options = OptionsFromJson(*optsIt);
                }
                catalog.encoders.push_back(std::move(encoder));
            }
        }

        if (const auto containersIt = payload.find("containers");
            containersIt != payload.end() && containersIt->is_array()) {
            for (const auto& container: *containersIt) {
                if (container.is_string()) {
                    catalog.containers.push_back(container.get<std::string>());
                }
            }
        }
        if (const auto rangeIt = payload.find("fpsRange");
            rangeIt != payload.end() && rangeIt->is_array() && rangeIt->size() == 2) {
            const json& range = *rangeIt;
            if (range[0].is_number_integer() && range[1].is_number_integer()) {
                catalog.minFps = range[0].get<int>();
                catalog.maxFps = range[1].get<int>();
            }
        }
    } catch (const std::exception&) {
        return {};
    }
    return catalog;
}

json ToJson(const CatalogResult& result) {
    json payload = ToJson(result.catalog);
    payload["ready"] = result.ready;
    payload["source"] = result.source;
    return payload;
}

CatalogResult CatalogResultFromJson(const json& payload) {
    CatalogResult result;
    if (!payload.is_object()) return result;
    try {
        result.ready = GetBool(payload, "ready", false);
        result.source = GetString(payload, "source");
        result.catalog = CatalogFromJson(payload);
    } catch (const std::exception&) {
        return {};
    }
    return result;
}

const char* ToString(SessionPhase phase) {
    using enum SessionPhase;
    switch (phase) {
    case Idle:
        return "idle";
    case WaitingTarget:
        return "waitingTarget";
    case OpeningEncoder:
        return "openingEncoder";
    case Recording:
        return "recording";
    }
    return "idle";
}

SessionPhase PhaseFromString(std::string_view text) {
    if (text == "waitingTarget") return SessionPhase::WaitingTarget;
    if (text == "openingEncoder") return SessionPhase::OpeningEncoder;
    if (text == "recording") return SessionPhase::Recording;
    return SessionPhase::Idle;
}

json ToJson(const StateSnapshot& state) {
    return json{
        {"recording", state.recording},
        {"pending", state.pending},
        {"live", state.live},
        {"phase", ToString(state.phase)},
        {"path", state.path},
        {"wallSeconds", state.wallSeconds},
        {"contentSeconds", state.contentSeconds},
        {"durationSeconds", state.durationSeconds},
        {"encodeFps", state.encodeFps},
        {"frames", state.frames},
        {"width", state.width},
        {"height", state.height},
        {"targetFps", state.targetFps},
        {"error", state.error},
        {"convert", state.convert},
        {"bytesWritten", state.bytesWritten},
        {"droppedFrames", state.droppedFrames},
        {"writeErrors", state.writeErrors},
        {"actualPixelFormat", state.actualPixelFormat},
        {"session",
         {
             {"encoder", state.encoder},
             {"pixelFormat", state.pixelFormat},
             {"container", state.container},
             {"avOptions", state.avOptions},
             {"hdr", state.hdr},
             {"colorRange", state.colorRange},
         }},
        {"look", LookToJson(state.look)},
    };
}

StateSnapshot StateFromJson(const json& payload) {
    StateSnapshot state{};
    if (!payload.is_object()) return state;
    try {
        state.recording = GetBool(payload, "recording", false);
        state.pending = GetBool(payload, "pending", false);
        state.live = GetBool(payload, "live", false);
        state.phase = PhaseFromString(GetString(payload, "phase", "idle"));
        state.wallSeconds = GetFloat<double>(payload, "wallSeconds", 0.0);
        state.contentSeconds = GetFloat<double>(payload, "contentSeconds", 0.0);
        state.durationSeconds = GetFloat<double>(payload, "durationSeconds", -1.0);
        state.encodeFps = GetFloat<double>(payload, "encodeFps", 0.0);
        state.frames = GetInt<std::int32_t>(payload, "frames", 0);
        state.width = GetInt<std::int32_t>(payload, "width", 0);
        state.height = GetInt<std::int32_t>(payload, "height", 0);
        state.targetFps = GetInt<std::int32_t>(payload, "targetFps", 0);
        state.path = GetString(payload, "path");
        state.error = GetString(payload, "error");
        state.convert = GetString(payload, "convert");
        state.bytesWritten = GetInt<std::int64_t>(payload, "bytesWritten", 0);
        state.droppedFrames = GetInt<std::int32_t>(payload, "droppedFrames", 0);
        state.writeErrors = GetInt<std::int32_t>(payload, "writeErrors", 0);
        state.actualPixelFormat = GetString(payload, "actualPixelFormat");
        if (const auto sessionIt = payload.find("session"); sessionIt != payload.end() && sessionIt->is_object()) {
            const json& session = *sessionIt;
            state.encoder = GetString(session, "encoder");
            state.pixelFormat = GetString(session, "pixelFormat");
            state.container = GetString(session, "container");
            state.avOptions = GetString(session, "avOptions");
            state.hdr = GetBool(session, "hdr", false);
            state.colorRange = GetInt<int>(session, "colorRange", 1);
        }
        if (const auto lookIt = payload.find("look"); lookIt != payload.end() && lookIt->is_object()) {
            state.look = LookFromJson(*lookIt);
        }
    } catch (const std::exception&) {
        return {};
    }
    return state;
}

json ToJson(const ProgressSnapshot& progress) {
    return json{
        {"frames", progress.frames},
        {"encodeFps", progress.encodeFps},
        {"wallSeconds", progress.wallSeconds},
        {"contentSeconds", progress.contentSeconds},
        {"bytesWritten", progress.bytesWritten},
        {"droppedFrames", progress.droppedFrames},
        {"writeErrors", progress.writeErrors},
    };
}

ProgressSnapshot ProgressFromJson(const json& payload) {
    ProgressSnapshot progress{};
    if (!payload.is_object()) return progress;
    try {
        progress.frames = GetInt<std::int32_t>(payload, "frames", 0);
        progress.encodeFps = GetFloat<double>(payload, "encodeFps", 0.0);
        progress.wallSeconds = GetFloat<double>(payload, "wallSeconds", 0.0);
        progress.contentSeconds = GetFloat<double>(payload, "contentSeconds", 0.0);
        progress.bytesWritten = GetInt<std::int64_t>(payload, "bytesWritten", 0);
        progress.droppedFrames = GetInt<std::int32_t>(payload, "droppedFrames", 0);
        progress.writeErrors = GetInt<std::int32_t>(payload, "writeErrors", 0);
    } catch (const std::exception&) {
        return {};
    }
    return progress;
}

ProgressSnapshot ProgressFromState(const StateSnapshot& state) {
    return ProgressSnapshot{
        .frames = state.frames,
        .encodeFps = state.encodeFps,
        .wallSeconds = state.wallSeconds,
        .contentSeconds = state.contentSeconds,
        .bytesWritten = state.bytesWritten,
        .droppedFrames = state.droppedFrames,
        .writeErrors = state.writeErrors,
    };
}

json ToJson(const HelloResult& hello) {
    return json{
        {"protocol", hello.protocol}, {"features", hello.features},   {"gameDir", hello.gameDir},
        {"pid", hello.pid},           {"state", ToJson(hello.state)},
    };
}

HelloResult HelloFromJson(const json& payload) {
    HelloResult hello{};
    if (!payload.is_object()) return hello;
    try {
        hello.protocol = GetInt<int>(payload, "protocol", 0);
        if (const auto featuresIt = payload.find("features"); featuresIt != payload.end() && featuresIt->is_array()) {
            for (const auto& entry: *featuresIt) {
                if (entry.is_string()) {
                    hello.features.push_back(entry.get<std::string>());
                }
            }
        }
        hello.gameDir = GetString(payload, "gameDir");
        hello.pid = GetInt<int>(payload, "pid", 0);
        if (const auto stateIt = payload.find("state"); stateIt != payload.end() && stateIt->is_object()) {
            hello.state = StateFromJson(*stateIt);
        }
    } catch (const std::exception&) {
        return {};
    }
    return hello;
}

json ToJson(const RpcError& error) {
    return json{
        {"code", error.code},
        {"message", error.message},
    };
}

RpcError RpcErrorFromJson(const json& payload) {
    RpcError error;
    if (!payload.is_object()) return error;
    try {
        error.code = GetString(payload, "code");
        error.message = GetString(payload, "message");
    } catch (const std::exception&) {
        return {};
    }
    return error;
}

json ToJson(const StartRequest& request) {
    return {
        {"settings",
         {
             {"encoder", request.settings.encoder},
             {"pixelFormat", request.settings.pixelFormat},
             {"container", request.settings.container},
             {"outWidth", request.settings.outWidth},
             {"outHeight", request.settings.outHeight},
             {"avOptions", request.settings.avOptions},
             {"movflags", request.settings.movflags},
             {"ioBufferMb", request.settings.ioBufferMb},
             {"hdr", request.settings.hdr},
             {"colorRange", static_cast<int>(request.settings.colorRange)},
             {"hdrPaperWhiteNits", request.settings.hdrPaperWhiteNits},
             {"hdrMaxNits", request.settings.hdrMaxNits},
             {"hdrRollOff", request.settings.hdrRollOff},
             {"hdrClli", request.settings.hdrClli},
             {"path", request.settings.path},
         }},
        {"live",
         {
             {"fps", request.live.fps},
             {"fullSong", request.live.fullSong},
             {"look",
              {
                  {"expandMode", request.live.look.expandMode},
                  {"supersample", request.live.look.supersample},
                  {"sweatLevel", request.live.look.sweatLevel},
                  {"targetShortEdge", request.live.look.targetShortEdge},
              }},
         }},
    };
}

bool FromJson(const json& payload, StartRequest& request, std::string& error) {
    if (!payload.is_object()) {
        error = "params must be an object";
        return false;
    }
    if (!payload.contains("settings") || !payload["settings"].is_object()) {
        error = "settings must be an object";
        return false;
    }
    try {
        const json& settings = payload["settings"];
        request.settings.encoder = settings.value("encoder", std::string{});
        request.settings.pixelFormat = settings.value("pixelFormat", std::string{});
        request.settings.container = settings.value("container", std::string{"mp4"});
        request.settings.outWidth = settings.value("outWidth", 0);
        request.settings.outHeight = settings.value("outHeight", 0);
        request.settings.avOptions = settings.value("avOptions", std::string{});
        request.settings.movflags = settings.value("movflags", std::string{});
        request.settings.ioBufferMb = settings.value("ioBufferMb", 0);
        request.settings.hdr = settings.value("hdr", false);
        request.settings.colorRange = static_cast<record::ColorRangeMode>(
            settings.value("colorRange", static_cast<int>(record::DefaultColorRange(request.settings.hdr)))
        );
        request.settings.hdrPaperWhiteNits = settings.value("hdrPaperWhiteNits", record::kHdrPaperWhiteDefault);
        request.settings.hdrMaxNits = settings.value("hdrMaxNits", record::kHdrMaxNitsDefault);
        request.settings.hdrRollOff = settings.value("hdrRollOff", true);
        request.settings.hdrClli = settings.value("hdrClli", false);
        request.settings.path = settings.value("path", std::string{});

        const json live = payload.value("live", json::object());
        if (!live.is_object()) {
            error = "live must be an object";
            return false;
        }
        request.live.fps = live.value("fps", record::kRecordFpsDefault);
        request.live.fullSong = live.value("fullSong", false);
        const json look = live.value("look", json::object());
        if (!look.is_object()) {
            error = "look must be an object";
            return false;
        }
        request.live.look.expandMode = look.value("expandMode", -1);
        request.live.look.supersample = static_cast<float>(look.value("supersample", 0.0));
        request.live.look.sweatLevel = look.value("sweatLevel", -1);
        request.live.look.targetShortEdge = look.value("targetShortEdge", 0);
    } catch (const std::exception& exception) {
        error = exception.what();
        return false;
    }
    return true;
}

StartRequestError ValidateStartRequest(const StartRequest& request, const CatalogSpec* catalog) {
    const record::EncoderSettings& settings = request.settings;
    const LiveOptions& live = request.live;

    if (settings.encoder.empty()) return StartRequestError::EncoderRequired;
    if (live.fps < record::kRecordFpsMin || live.fps > record::kRecordFpsMax) {
        return StartRequestError::FpsRange;
    }
    if (settings.path.empty()) return StartRequestError::PathRequired;
    if (live.look.expandMode != -1 &&
        (live.look.expandMode < record::kExpandModeMin || live.look.expandMode > record::kExpandModeMax)) {
        return StartRequestError::ExpandRange;
    }
    if (live.look.targetShortEdge != 0 &&
        (live.look.targetShortEdge < record::kLiveTargetShortEdgeMin ||
         live.look.targetShortEdge > record::kLiveTargetShortEdgeMax)) {
        return StartRequestError::TargetShortEdgeRange;
    }
    // Absolute target wins over ratio; negated range check rejects NaN as well as out-of-range.
    if (live.look.targetShortEdge == 0 && live.look.supersample != 0.0f &&
        !(live.look.supersample >= record::kSupersampleMin && live.look.supersample <= record::kSupersampleMax)) {
        return StartRequestError::SupersampleRange;
    }
    if (live.look.sweatLevel != -1 &&
        (live.look.sweatLevel < record::kSweatLevelMin || live.look.sweatLevel > record::kSweatLevelMax)) {
        return StartRequestError::SweatRange;
    }
    if (!ValidOutputSize(settings.outWidth)) return StartRequestError::OutWidthRange;
    if (!ValidOutputSize(settings.outHeight)) return StartRequestError::OutHeightRange;
    if (!settings.container.empty() && !record::IsContainer(settings.container)) {
        return StartRequestError::ContainerUnsupported;
    }
    if (settings.ioBufferMb < 0 || settings.ioBufferMb > record::kMaxIoBufferMb) {
        return StartRequestError::IoBufferMbRange;
    }
    const int colorRangeInt = static_cast<int>(settings.colorRange);
    if (colorRangeInt < 0 || colorRangeInt > 1) {
        return StartRequestError::ColorRangeInvalid;
    }
    if (settings.hdr) {
        if (!(settings.hdrPaperWhiteNits >= record::kHdrPaperWhiteMin &&
              settings.hdrPaperWhiteNits <= record::kHdrPaperWhiteMax) ||
            !(settings.hdrMaxNits >= settings.hdrPaperWhiteNits && settings.hdrMaxNits <= record::kHdrMaxNitsMax)) {
            return StartRequestError::HdrNitsInvalid;
        }
        if (settings.encoder.find("264") != std::string::npos) {
            return StartRequestError::HdrRequires10BitEncoder;
        }
    }

    if (catalog && !catalog->encoders.empty()) {
        const EncoderSpec* encoder = FindEncoder(*catalog, settings.encoder);
        if (!encoder) return StartRequestError::EncoderUnknown;
        if (settings.hdr && (encoder->family == "h264" || !encoder->supports10Bit)) {
            return StartRequestError::HdrRequires10BitEncoder;
        }
        if (!settings.pixelFormat.empty()) {
            const std::uint32_t bit = record::PixelFormatBitForName(settings.pixelFormat);
            if (bit == 0) return StartRequestError::PixelFormatUnsupported;
            if (encoder->pixelFormatMask != 0 && (encoder->pixelFormatMask & bit) == 0) {
                return StartRequestError::PixelFormatUnsupported;
            }
            if (settings.hdr && (bit & record::kPixelFormatDepth10) == 0) {
                return StartRequestError::HdrRequires10BitFormat;
            }
        }
    } else if (!settings.pixelFormat.empty()) {
        const std::uint32_t bit = record::PixelFormatBitForName(settings.pixelFormat);
        if (bit == 0) return StartRequestError::PixelFormatUnsupported;
        if (settings.hdr && (bit & record::kPixelFormatDepth10) == 0) {
            return StartRequestError::HdrRequires10BitFormat;
        }
    }
    return StartRequestError::None;
}

const char* StartRequestErrorText(StartRequestError error) {
    using enum StartRequestError;
    switch (error) {
    case None:
        return "";
    case EncoderRequired:
        return "encoder is required";
    case EncoderUnknown:
        return "unknown encoder";
    case PixelFormatUnsupported:
        return "unsupported pixel format";
    case FpsRange:
        return "fps out of range";
    case PathRequired:
        return "path is required";
    case ExpandRange:
        return "expandMode out of range";
    case SupersampleRange:
        return "supersample out of range";
    case TargetShortEdgeRange:
        return "target short edge out of range";
    case SweatRange:
        return "sweatLevel out of range";
    case OutWidthRange:
        return "output width out of range";
    case OutHeightRange:
        return "output height out of range";
    case ContainerUnsupported:
        return "unsupported container";
    case IoBufferMbRange:
        return "ioBufferMb out of range";
    case HdrRequires10BitEncoder:
        return "HDR requires a 10-bit HEVC/AV1 encoder";
    case HdrRequires10BitFormat:
        return "HDR requires a 10-bit pixel format";
    case ColorRangeInvalid:
        return "invalid colorRange value";
    case HdrNitsInvalid:
        return "invalid HDR nits range";
    }
    return "";
}

} // namespace record_ipc
