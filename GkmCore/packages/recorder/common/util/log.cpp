#include "recorder/common/util/log.hpp"

#include <mutex>

namespace record {

namespace {

std::mutex logMutex;
LogSink logSink = nullptr;

} // namespace

void SetLogSink(LogSink sink) {
    std::scoped_lock lock(logMutex);
    logSink = sink;
}

void WriteLogLine(std::string_view line) {
    LogSink sink;
    {
        std::scoped_lock lock(logMutex);
        sink = logSink;
    }
    if (sink) {
        sink(line);
        return;
    }
    const std::string text = std::string(line) + "\n";
    OutputDebugStringA(text.c_str());
}

} // namespace record
