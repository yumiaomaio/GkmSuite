#pragma once

#include <string>

// Captures FFmpeg WARNING/ERROR av_log messages while opening a codec for user-facing errors.
namespace record::encode::avlog {

void Install();

class Capture {
public:
    Capture();
    ~Capture();
    Capture(const Capture&) = delete;
    Capture& operator=(const Capture&) = delete;

    std::string Take();

    void AppendLine(const char* line);

private:
    Capture* previous_ = nullptr;
    std::string buffer_;
    bool active_ = false;
};

class ScopedSuppress {
public:
    ScopedSuppress();
    ~ScopedSuppress();
    ScopedSuppress(const ScopedSuppress&) = delete;
    ScopedSuppress& operator=(const ScopedSuppress&) = delete;

private:
    bool active_ = false;
};

} // namespace record::encode::avlog
