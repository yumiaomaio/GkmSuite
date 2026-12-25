/**
 * @file bootstrap.cpp
 * @brief DLL entry point and process-locale helper.
 *
 * Key Mechanisms:
 * - Target Process Gate: Only initializes hooks when injected into gakumas.exe.
 * - PE Link Timestamp: Reads the DLL's IMAGE_NT_HEADERS timestamp for diagnostic logging.
 */

#include "core/config/camera.hpp"
#include "core/config/main.hpp"
#include "core/hook_engine.hpp"
#include "core/util/lang.hpp"
#include "core/util/log.hpp"

#include <windows.h>

#include <ctime>
#include <cwchar>
#include <string>

HINSTANCE moduleHandle = nullptr;

namespace {

constexpr bool kLog = true;
bool isTargetProcess = false;

bool IsTargetProcess() {
    wchar_t modulePath[MAX_PATH]{};
    const DWORD len = GetModuleFileNameW(nullptr, modulePath, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return false;

    const wchar_t* base = modulePath;
    for (const wchar_t* p = modulePath; *p; ++p) {
        if (*p == L'\\' || *p == L'/') {
            base = p + 1;
        }
    }
    return _wcsicmp(base, L"gakumas.exe") == 0;
}

std::wstring GetLinkTimestamp() {
    const auto base = reinterpret_cast<uintptr_t>(moduleHandle);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + static_cast<uintptr_t>(dos->e_lfanew));
    const time_t t = nt->FileHeader.TimeDateStamp;
    tm localTm{};
    localtime_s(&localTm, &t);
    wchar_t buf[32]{};
    wcsftime(buf, std::size(buf), L"%Y-%m-%d %H:%M:%S", &localTm);
    return buf;
}

} // namespace

namespace Lang {

bool IsChinese() {
    static const bool zh = (PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_CHINESE);
    return zh;
}

} // namespace Lang

int __stdcall DllMain(HINSTANCE dllModule, DWORD reason, LPVOID reserved) {
    if (reason == DLL_PROCESS_ATTACH) {
        moduleHandle = dllModule;

        if (!IsTargetProcess()) return 1;
        isTargetProcess = true;

        HMODULE pinned = nullptr;
        GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
            reinterpret_cast<LPCWSTR>(dllModule), &pinned
        );

        HookEngine::Init();
        log_write<kLog>(L"[hook] Gakumas Minimal Hook Loaded! (link={})\n", GetLinkTimestamp());
        Config::main.DumpToLog();
        Config::camera.DumpToLog();
    } else if (reason == DLL_PROCESS_DETACH) {
        if (!isTargetProcess) return 1;
        const bool isProcessTerminate = (reserved != nullptr);
        HookEngine::Shutdown(isProcessTerminate);
        if (!isProcessTerminate) {
            log_shutdown();
        }
    }
    return 1;
}
