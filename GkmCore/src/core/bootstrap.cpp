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
#include <string>

HINSTANCE moduleHandle = nullptr;

namespace {

constexpr bool kLog = true;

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

        wchar_t moduleName[MAX_PATH]{};
        GetModuleFileNameW(nullptr, moduleName, MAX_PATH);
        if (!std::wstring_view(moduleName).contains(L"gakumas.exe")) return 1;

        HookEngine::Init();
        log_write<kLog>(L"[hook] Gakumas Minimal Hook Loaded! (link={})\n", GetLinkTimestamp());
        Config::main.DumpToLog();
        Config::camera.DumpToLog();
    } else if (reason == DLL_PROCESS_DETACH) {
        HookEngine::Shutdown(reserved != nullptr);
        log_shutdown();
    }
    return 1;
}
