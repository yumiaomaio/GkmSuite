#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "recorder/common/encoder_settings.hpp"
#include "recorder/common/pixel_format_bits.hpp"

namespace record {

constexpr int kEncoderHardware = 0;
constexpr int kEncoderCpu = 3;

constexpr int kCpuInputRgba = 0;
constexpr int kCpuInputNv12 = 1;
constexpr int kCpuInputYuv444 = 2;

struct EncoderInfo {
    std::string name;
    std::string description;
    std::string family;
    bool hardware = false;
    bool supports8Bit = false;
    bool supports10Bit = false;
    int32_t pixelFormatMask = 0; // bit layout in pixel_format_bits.hpp
    bool cuda444 = false;
};

struct StartContext {
    void* sourceTexture = nullptr; // ID3D11Texture2D*
    int width = 0;
    int height = 0;
    int fps = 60;
    int cpuInput = kCpuInputNv12;
};

struct StartParams {
    EncoderSettings settings;
    StartContext context;
};

enum StartStatus : int32_t {
    kStatusSuccess = 0,
    kStatusNotStarted = -1,

    kStatusNoSource = -10,
    kStatusNoDevice = -11,
    kStatusNoContext = -12,
    kStatusEncoderNotFound = -14,
    kStatusHwDeviceAlloc = -15,
    kStatusHwDeviceInit = -16,
    kStatusHwFramesInit = -17,
    kStatusOutputContext = -18,
    kStatusCodecOpen = -19,
    kStatusIoOpen = -20,
    kStatusWriteHeader = -21,
    kStatusCodecAlloc = -22,
    kStatusPixelFormat = -23,
    kStatusCudaUnavailable = -24,

    kStatusUnavailable = -30,
    kStatusSwsContext = -36,
    kStatusFrameBuffer = -37,

    // Previous writer thread could not be joined and was leaked intentionally.
    kStatusEngineWedged = -40,
    kStatusContainerUnsupported = -41,
};

enum class EncodeErrorKind {
    None = 0,
    InvalidOption,
    InternalError,
};

struct EncodeError {
    EncodeErrorKind kind = EncodeErrorKind::None;
    int32_t statusCode = 0;
    std::string details;
};

struct ProbeRequest {
    void* sourceTexture = nullptr; // optional ID3D11Texture2D*
    const char* adapterLuid = nullptr; // optional 8-byte LUID when sourceTexture is null
    // Wraps probe-thread device creation and probing (e.g. to suppress game device capture hooks).
    std::function<void(const std::function<void()>&)> runScoped;
};

bool ValidateSourceTexture(void* nativeTexture, int width, int height, bool hdr = false);
std::vector<EncoderInfo> ProbedEncoders();
bool RequestEncoderProbe(ProbeRequest request = {});
void SetEncoderProbeCallback(std::function<void()> callback);

bool StartRecording(const StartParams& params, int32_t* statusOut = nullptr);
bool AppendFrame(void* sourceTexture, int width, int height, int64_t timestampNs);
bool StopRecording();

std::wstring OutputPath();
std::string_view ActiveConversionMode();
std::string ActivePixelFormatName();
std::int64_t BytesWritten();
int WriteErrorCount();
const wchar_t* StartStatusToString(int32_t status);

EncodeError GetLastEncodeError();
void SetLastEncodeError(const EncodeError& error);
void ClearLastEncodeError();

struct SessionStats {
    uint64_t frames = 0;
    uint64_t failures = 0;
    int writeErrors = 0;
};

class Session {
public:
    Session() = default;
    ~Session();

    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
    Session(Session&&) = delete;
    Session& operator=(Session&&) = delete;

    bool start(const StartParams& params, int32_t* statusOut = nullptr);
    bool submit(void* sourceTexture, int64_t ptsNs);
    void stop();

    [[nodiscard]] bool active() const { return active_; }
    [[nodiscard]] const StartParams& params() const { return params_; }
    [[nodiscard]] int write_errors() const { return WriteErrorCount(); }
    [[nodiscard]] SessionStats stats() const;

private:
    StartParams params_;
    SessionStats stats_;
    bool active_ = false;
};

} // namespace record
