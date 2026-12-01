#include "recorder/engine/encode/ffmpeg/avlog.hpp"

extern "C" {
#include <libavutil/log.h>
}

#include <cstdarg>
#include <mutex>
#include <string>
#include <utility>

namespace {

constexpr size_t kMaxCaptureBytes = 4096;
constexpr int kCapturedLevel = AV_LOG_WARNING;

thread_local record::encode::avlog::Capture* activeCapture = nullptr;
thread_local int suppressDepth = 0;
thread_local int printPrefix = 1;

void CaptureCallback(void* avcl, int level, const char* fmt, va_list vl) {
    if (level <= AV_LOG_QUIET) return;

    if (activeCapture && level <= kCapturedLevel) {
        char line[512] = {};
        va_list copy;
        va_copy(copy, vl);
        av_log_format_line2(avcl, level, fmt, copy, line, sizeof(line), &printPrefix);
        va_end(copy);
        activeCapture->AppendLine(line);
        return;
    }

    if (suppressDepth > 0) return;
    av_log_default_callback(avcl, level, fmt, vl);
}

} // namespace

namespace record::encode::avlog {

void Install() {
    static std::once_flag once;
    std::call_once(once, [] { av_log_set_callback(&CaptureCallback); });
}

Capture::Capture() {
    Install();
    previous_ = activeCapture;
    activeCapture = this;
    active_ = true;
}

Capture::~Capture() {
    if (!active_) return;
    activeCapture = previous_;
    previous_ = nullptr;
    active_ = false;
}

void Capture::AppendLine(const char* line) {
    if (!line || buffer_.size() >= kMaxCaptureBytes) return;
    buffer_ += line;
}

std::string Capture::Take() {
    std::string text = std::move(buffer_);
    buffer_.clear();
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' ')) {
        text.pop_back();
    }
    return text;
}

ScopedSuppress::ScopedSuppress() {
    Install();
    ++suppressDepth;
    active_ = true;
}

ScopedSuppress::~ScopedSuppress() {
    if (!active_) return;
    if (suppressDepth > 0) --suppressDepth;
    active_ = false;
}

} // namespace record::encode::avlog
