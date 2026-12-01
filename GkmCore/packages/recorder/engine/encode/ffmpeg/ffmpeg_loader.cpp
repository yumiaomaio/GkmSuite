#include "recorder/engine/encode/ffmpeg/ffmpeg_loader.hpp"

#include "../../../common/util/log.hpp"
#include "recorder/common/util/module.hpp"

#include <windows.h>
#include <delayimp.h>

#include <algorithm>
#include <array>
#include <cwchar>
#include <filesystem>
#include <mutex>
#include <string>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libswscale/swscale.h>
}

namespace {

namespace fs = std::filesystem;

constexpr bool kLog = true;
constexpr DWORD kMaxModulePathChars = 32768;

#define GKMHOOK_FFMPEG_WSTR_IMPL(x) L#x
#define GKMHOOK_FFMPEG_WSTR(x) GKMHOOK_FFMPEG_WSTR_IMPL(x)

constexpr std::array<const wchar_t*, 4> kManagedFfmpegDlls = {
    L"avcodec-" GKMHOOK_FFMPEG_WSTR(LIBAVCODEC_VERSION_MAJOR) L".dll",
    L"avformat-" GKMHOOK_FFMPEG_WSTR(LIBAVFORMAT_VERSION_MAJOR) L".dll",
    L"avutil-" GKMHOOK_FFMPEG_WSTR(LIBAVUTIL_VERSION_MAJOR) L".dll",
    L"swscale-" GKMHOOK_FFMPEG_WSTR(LIBSWSCALE_VERSION_MAJOR) L".dll",
};

#undef GKMHOOK_FFMPEG_WSTR
#undef GKMHOOK_FFMPEG_WSTR_IMPL

bool IsManagedFfmpegDll(const std::wstring& filename) {
    if (filename.empty()) return false;
    return std::ranges::any_of(kManagedFfmpegDlls, [&](const wchar_t* managed) {
        return _wcsicmp(filename.c_str(), managed) == 0;
    });
}

fs::path ModuleDir() {
    std::wstring buffer(MAX_PATH, L'\0');
    for (;;) {
        const DWORD len = GetModuleFileNameW(record::ModuleHandle(), buffer.data(), static_cast<DWORD>(buffer.size()));
        if (len == 0) return {};
        if (len < buffer.size()) {
            buffer.resize(len);
            return fs::path(buffer).parent_path();
        }
        if (buffer.size() >= kMaxModulePathChars) return {};
        buffer.resize(std::min<size_t>(buffer.size() * 2, kMaxModulePathChars));
    }
}

FARPROC WINAPI FfmpegDelayLoadHook(unsigned notify, PDelayLoadInfo info) {
    if (notify != dliNotePreLoadLibrary || !info || !info->szDll) return nullptr;

    const std::wstring filename = fs::path(record::utf8_to_wstr(info->szDll)).filename().wstring();
    if (!IsManagedFfmpegDll(filename)) return nullptr;

    const fs::path moduleDir = ModuleDir();
    if (!moduleDir.empty() && moduleDir.is_absolute()) {
        const fs::path candidates[] = {
            moduleDir / record::kDataDirName / L"ffmpeg" / filename,
            moduleDir / filename,
        };
        for (const fs::path& candidate: candidates) {
            if (!candidate.is_absolute()) continue;
            HMODULE module = LoadLibraryExW(
                candidate.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS
            );
            if (module) {
                log_write<kLog>(L"[record] avcodec: loaded '{}'\n", candidate.wstring());
                return reinterpret_cast<FARPROC>(module);
            }
        }
    }

    // Search safe system/application directories without falling back to the current working directory.
    if (HMODULE module = LoadLibraryExW(filename.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DEFAULT_DIRS)) {
        log_write<kLog>(L"[record] avcodec: loaded '{}' from default safe dirs\n", filename);
        return reinterpret_cast<FARPROC>(module);
    }

    // Abort delay-load before MSVC falls back to LoadLibraryExA(..., 0), which searches CWD.
    ULONG_PTR arg = reinterpret_cast<ULONG_PTR>(info);
    RaiseException(VcppException(ERROR_SEVERITY_ERROR, ERROR_MOD_NOT_FOUND), 0, 1, &arg);
    return nullptr;
}

bool available = false;
char unavailableReason[256] = {};

// SEH prevents missing delay-loaded FFmpeg DLLs from crashing the host process.
bool ProbeFfmpeg() {
    __try {
        struct DllVersionCheck {
            const char* name;
            unsigned int version;
            int expectedMajor;
        };
        const DllVersionCheck checks[] = {
            {.name = "avcodec", .version = avcodec_version(), .expectedMajor = LIBAVCODEC_VERSION_MAJOR},
            {.name = "avformat", .version = avformat_version(), .expectedMajor = LIBAVFORMAT_VERSION_MAJOR},
            {.name = "avutil", .version = avutil_version(), .expectedMajor = LIBAVUTIL_VERSION_MAJOR},
            {.name = "swscale", .version = swscale_version(), .expectedMajor = LIBSWSCALE_VERSION_MAJOR},
        };
        for (const DllVersionCheck& check: checks) {
            const int major = static_cast<int>(AV_VERSION_MAJOR(check.version));
            if (major != check.expectedMajor) {
                _snprintf_s(
                    unavailableReason, sizeof(unavailableReason), _TRUNCATE, "%s major %d != expected %d", check.name,
                    major, check.expectedMajor
                );
                return false;
            }
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        _snprintf_s(
            unavailableReason, sizeof(unavailableReason), _TRUNCATE,
            "FFmpeg DLLs could not be loaded (delay-load raised)"
        );
        return false;
    }
}

} // namespace

extern "C" const PfnDliHook __pfnDliNotifyHook2 = FfmpegDelayLoadHook;

namespace record::encode {

bool FfmpegAvailable() {
    static std::once_flag once;
    std::call_once(once, [] {
        available = ProbeFfmpeg();
        if (!available) {
            log_write<kLog>(L"[record] avcodec: unavailable ({})\n", record::utf8_to_wstr(unavailableReason));
        }
    });
    return available;
}

} // namespace record::encode
