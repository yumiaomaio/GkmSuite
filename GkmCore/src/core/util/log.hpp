#pragma once
#include <algorithm>
#include <atomic>
#include <filesystem>
#include <format>
#include <mutex>
#include <string_view>
#include <utility>
#include <vector>
#include "core/util/data_dir.hpp"
#include "core/util/platform.hpp"

#ifndef GKMHOOK_DBG
#define GKMHOOK_DBG 1
#endif

#ifndef GKMHOOK_VERBOSE_LOG
#define GKMHOOK_VERBOSE_LOG 0
#endif

// CONFIG_DIR is provided by core/util/data_dir.hpp.
constexpr auto LOG_FILENAME = L"gkmhook.log";
constexpr size_t kMaxRotatedLogs = 5;
constexpr bool kLogEnabled = true;
constexpr bool kDbgEnabled = GKMHOOK_DBG != 0;
constexpr bool kVerboseLog = GKMHOOK_VERBOSE_LOG != 0;

inline void* logFile = nullptr;
inline std::atomic<bool> logFileActive{false};
inline std::mutex logMutex;

inline std::wstring FormatLogFileTimestamp(const FILETIME& ft) {
    FILETIME localFt{};
    SYSTEMTIME st{};
    if (!FileTimeToLocalFileTime(&ft, &localFt) || !FileTimeToSystemTime(&localFt, &st)) {
        GetLocalTime(&st);
    }
    return std::format(L"{:04d}-{:02d}-{:02d}_{:02d}-{:02d}-{:02d}",
                       st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
}

inline void RotateExistingLog(
    const std::filesystem::path& baseDir,
    size_t maxRotatedLogs,
    std::wstring_view logFilename = LOG_FILENAME
) {
    const std::filesystem::path logDef(logFilename);
    const std::wstring stem = logDef.stem().wstring();
    const std::wstring ext = logDef.extension().wstring();
    const auto logPath = baseDir / logFilename;

    WIN32_FILE_ATTRIBUTE_DATA attr{};
    if (GetFileAttributesExW(logPath.c_str(), GetFileExInfoStandard, &attr) &&
        (attr.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        const std::wstring stamp = FormatLogFileTimestamp(attr.ftLastWriteTime);
        auto archivedPath = baseDir / std::format(L"{}_{}{}", stem, stamp, ext);
        for (int suffix = 1;
             GetFileAttributesW(archivedPath.c_str()) != INVALID_FILE_ATTRIBUTES && suffix <= 999;
             ++suffix) {
            archivedPath = baseDir / std::format(L"{}_{}_{}{}", stem, stamp, suffix, ext);
        }
        MoveFileExW(logPath.c_str(), archivedPath.c_str(), 0);
    }

    struct ArchivedLog {
        FILETIME lastWrite{};
        std::wstring name;
        std::filesystem::path fullPath;
    };
    std::vector<ArchivedLog> archived;

    const std::wstring pattern = (baseDir / std::format(L"{}_*{}", stem, ext)).wstring();
    WIN32_FIND_DATAW fd{};
    HANDLE hFind = FindFirstFileW(pattern.c_str(), &fd);
    if (hFind != INVALID_HANDLE_VALUE) {
        do {
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) continue;
            archived.push_back({fd.ftLastWriteTime, fd.cFileName, baseDir / fd.cFileName});
        } while (FindNextFileW(hFind, &fd));
        FindClose(hFind);
    }

    if (archived.size() > maxRotatedLogs) {
        std::sort(archived.begin(), archived.end(), [](const ArchivedLog& a, const ArchivedLog& b) {
            const LONG cmp = CompareFileTime(&a.lastWrite, &b.lastWrite);
            if (cmp != 0) return cmp < 0;
            return a.name < b.name;
        });
        const size_t excess = archived.size() - maxRotatedLogs;
        for (size_t i = 0; i < excess; ++i) {
            DeleteFileW(archived[i].fullPath.c_str());
        }
    }
}

inline void log_init(bool fileEnabled, size_t maxRotatedLogs = kMaxRotatedLogs) {
    if (fileEnabled) {
        std::scoped_lock lock(logMutex);
        if (logFile) return;

        auto dir = DllDir();
        if (dir.empty()) return;

        auto baseDir = std::filesystem::path(dir) / CONFIG_DIR;
        CreateDirectoryW(baseDir.c_str(), nullptr);
        RotateExistingLog(baseDir, maxRotatedLogs);
        auto logPath = baseDir / LOG_FILENAME;
        logFile = CreateFileW(logPath.c_str(), GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (logFile == INVALID_HANDLE_VALUE) {
            logFile = nullptr;
        }
        logFileActive.store(logFile != nullptr, std::memory_order_release);
    }
}

inline bool log_file_enabled() noexcept {
    return logFileActive.load(std::memory_order_acquire);
}

inline void log_flush() {
    std::scoped_lock lock(logMutex);
    if (logFile) {
        FlushFileBuffers(logFile);
    }
}

inline void log_shutdown() {
    std::scoped_lock lock(logMutex);
    if (logFile) {
        FlushFileBuffers(logFile);
        CloseHandle(logFile);
        logFile = nullptr;
    }
    logFileActive.store(false, std::memory_order_release);
}

inline void WriteTimestampedLine(void* fileHandle, std::string_view line) {
    if (!fileHandle) return;
    while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) {
        line.remove_suffix(1);
    }

    SYSTEMTIME st;
    GetLocalTime(&st);
    char ts[32];
    snprintf(ts, sizeof(ts), "[%02u:%02u:%02u.%03u] ", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    DWORD w;
    WriteFile(fileHandle, ts, static_cast<DWORD>(strlen(ts)), &w, nullptr);
    if (!line.empty()) {
        WriteFile(fileHandle, line.data(), static_cast<DWORD>(line.size()), &w, nullptr);
    }
    WriteFile(fileHandle, "\r\n", 2, &w, nullptr);
}

inline void WriteLogLine(std::string_view line) {
    std::scoped_lock lock(logMutex);
    WriteTimestampedLine(logFile, line);
}

template <bool Enabled = true, typename... Args>
void log_write(std::wformat_string<Args...> fmt, Args&&... args) {
    if constexpr (Enabled && kLogEnabled) {
        std::wstring buf = std::format(fmt, std::forward<Args>(args)...);
        if constexpr (kDbgEnabled)
            OutputDebugStringW(buf.c_str());
        WriteLogLine(wstr_to_utf8(buf));
    }
}

template <bool Enabled = true, typename... Args>
void log_write(std::format_string<Args...> fmt, Args&&... args) {
    if constexpr (Enabled && kLogEnabled) {
        std::string buf = std::format(fmt, std::forward<Args>(args)...);
        if constexpr (kDbgEnabled)
            OutputDebugStringW(utf8_to_wstr(buf).c_str());
        WriteLogLine(buf);
    }
}
