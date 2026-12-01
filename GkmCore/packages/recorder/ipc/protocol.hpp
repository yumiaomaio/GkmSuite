#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include "recorder/common/encoder_settings.hpp"
#include "recorder/common/option_kind.hpp"
#include "recorder/common/record_limits.hpp"

namespace record_ipc {

struct EnumSpec {
    std::string name;
    std::int64_t value = 0;
    std::string help;
};

struct OptionSpec {
    std::string name;
    std::string help;
    std::string unit;
    record::OptionKind kind = record::OptionKind::Int;
    double min = 0.0;
    double max = 0.0;
    bool hasRange = false;
    std::string defaultText;
    std::vector<EnumSpec> enums;
};

struct EncoderSpec {
    std::string name;
    std::string description;
    std::string family;
    bool hardware = false;
    bool supports8Bit = false;
    bool supports10Bit = false;
    std::uint32_t pixelFormatMask = 0;
    bool cuda444 = false;
    std::vector<OptionSpec> options;
};

struct CatalogSpec {
    std::vector<EncoderSpec> encoders;
    std::vector<std::string> containers;
    int minFps = record::kRecordFpsMin;
    int maxFps = record::kRecordFpsMax;
};

struct CatalogResult {
    bool ready = false;
    std::string source;
    CatalogSpec catalog;
};

enum class SessionPhase {
    Idle,
    WaitingTarget,
    OpeningEncoder,
    Recording,
};

struct LookSnapshot {
    bool valid = false;
    int expandMode = -1; // 0 Native / 1 Fill / 2 Lock16_9 / 3 Lock21_9
    float supersample = 0.0f;
    int sweatLevel = -1; // 0 natural / 1 no highlights / 2 no sweat
    std::int32_t sourceWidth = 0;
    std::int32_t sourceHeight = 0;
    float fillAspect = 0.0f; // 0 = unknown
};

struct StateSnapshot {
    bool recording = false;
    bool pending = false;
    bool live = false;
    SessionPhase phase = SessionPhase::Idle;
    double wallSeconds = 0.0;
    double contentSeconds = 0.0;
    double durationSeconds = -1.0; // < 0 when unknown
    double encodeFps = 0.0;
    std::int32_t frames = 0;
    std::int32_t width = 0;
    std::int32_t height = 0;
    std::int32_t targetFps = 0;
    std::string path;
    std::string error;
    std::string convert; // "gpu", "nv12", "p010", "yuv444", "rgba"; empty when idle
    std::string encoder;
    std::string pixelFormat;
    std::string container;
    std::string avOptions;
    std::string actualPixelFormat; // resolved SW pixel format after hardware/10-bit remaps
    bool hdr = false;
    int colorRange = 1;
    std::int64_t bytesWritten = 0;
    std::int32_t droppedFrames = 0;
    std::int32_t writeErrors = 0;
    LookSnapshot look;
};

struct ProgressSnapshot {
    std::int32_t frames = 0;
    double encodeFps = 0.0;
    double wallSeconds = 0.0;
    double contentSeconds = 0.0;
    std::int64_t bytesWritten = 0;
    std::int32_t droppedFrames = 0;
    std::int32_t writeErrors = 0;
};

struct HelloResult {
    int protocol = 0;
    std::vector<std::string> features;
    std::string gameDir;
    int pid = 0;
    StateSnapshot state;
};

struct RpcError {
    std::string code;
    std::string message;

    [[nodiscard]] bool ok() const { return code.empty() && message.empty(); }
};

// Sentinel values keep the current game setting; overrides are restored when recording stops.
struct LookOptions {
    int expandMode = -1; // -1 keep; 0 Native, 1 Fill, 2 Lock16_9, 3 Lock21_9
    float supersample = 0; // 0 keep; otherwise area ratio [1, 16]
    int sweatLevel = -1; // -1 keep; 0 natural, 1 no highlights, 2 no sweat
    int targetShortEdge = 0; // 0 keep; pins Live RT short edge for this session (wins over supersample)
};

struct LiveOptions {
    int fps = record::kRecordFpsDefault;
    bool fullSong = false;
    LookOptions look;
};

struct StartRequest {
    record::EncoderSettings settings;
    LiveOptions live;
};

// Protocol-level validity of a start payload shared by hook server, CLI, and TUI.
enum class StartRequestError {
    None,
    EncoderRequired,
    EncoderUnknown,
    PixelFormatUnsupported,
    FpsRange,
    PathRequired,
    ExpandRange,
    SupersampleRange,
    SweatRange,
    TargetShortEdgeRange,
    OutWidthRange,
    OutHeightRange,
    ContainerUnsupported,
    IoBufferMbRange,
    HdrRequires10BitEncoder,
    HdrRequires10BitFormat,
    ColorRangeInvalid,
    HdrNitsInvalid,
};

nlohmann::json ToJson(const EncoderSpec& encoder);
nlohmann::json ToJson(const CatalogSpec& catalog);
CatalogSpec CatalogFromJson(const nlohmann::json& payload);

nlohmann::json ToJson(const CatalogResult& result);
CatalogResult CatalogResultFromJson(const nlohmann::json& payload);

const char* ToString(SessionPhase phase);
SessionPhase PhaseFromString(std::string_view text);
nlohmann::json ToJson(const StateSnapshot& state);
StateSnapshot StateFromJson(const nlohmann::json& payload);

nlohmann::json ToJson(const ProgressSnapshot& progress);
ProgressSnapshot ProgressFromJson(const nlohmann::json& payload);
ProgressSnapshot ProgressFromState(const StateSnapshot& state);

nlohmann::json ToJson(const HelloResult& hello);
HelloResult HelloFromJson(const nlohmann::json& payload);

nlohmann::json ToJson(const RpcError& error);
RpcError RpcErrorFromJson(const nlohmann::json& payload);

nlohmann::json ToJson(const StartRequest& request);
bool FromJson(const nlohmann::json& payload, StartRequest& request, std::string& error);

// `catalog` is optional: when non-empty, encoder name and pixel format are checked against probed capabilities.
StartRequestError ValidateStartRequest(const StartRequest& request, const CatalogSpec* catalog = nullptr);
const char* StartRequestErrorText(StartRequestError error);

} // namespace record_ipc
