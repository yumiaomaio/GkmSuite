#pragma once

#include <string_view>

#ifndef RECORD_LOG_NO_GLOBALS
#include <format>
#include <string>
#include <utility>
#endif

#include "utf8.hpp"

namespace record {

using LogSink = void (*)(std::string_view line);

// Installs the host logger. The default sink writes to OutputDebugStringA so tools and tests do
// not need to link the hook logger.
void SetLogSink(LogSink sink);
void WriteLogLine(std::string_view line);

} // namespace record

#ifndef RECORD_LOG_NO_GLOBALS
// Same call shape as the hook logger, so the recorder code does not depend on src/core.
template<bool Enabled = true, typename... Args> void log_write(std::wformat_string<Args...> fmt, Args&&... args) {
    if constexpr (Enabled) {
        const std::wstring text = std::format(fmt, std::forward<Args>(args)...);
        record::WriteLogLine(record::wstr_to_utf8(text));
    }
}

template<bool Enabled = true, typename... Args> void log_write(std::format_string<Args...> fmt, Args&&... args) {
    if constexpr (Enabled) {
        record::WriteLogLine(std::format(fmt, std::forward<Args>(args)...));
    }
}
#endif
