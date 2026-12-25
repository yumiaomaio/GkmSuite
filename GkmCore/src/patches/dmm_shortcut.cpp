/**
 * @file dmm_shortcut.cpp
 * @brief Auto-updates a gakumas.lnk shortcut with DMM launch parameters when launched via DMM.
 *
 * Extracts only the four recognized DMM arguments from the current process command line
 * (/viewer_id=, /onetime_token=, /open_id=, /pf_access_token=), overwriting gakumas.lnk
 * in either the game directory or the user's desktop. Raw parameter values are never logged.
 */

#include "core/config/main.hpp"
#include "core/hook_engine.hpp"
#include "core/hook_registry.hpp"
#include "core/util/log.hpp"

#include <windows.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <array>
#include <cwctype>
#include <filesystem>
#include <string>
#include <string_view>

namespace {

constexpr bool kLog = true;
constexpr wchar_t kShortcutName[] = L"gakumas.lnk";

constexpr std::array<std::wstring_view, 4> kDmmParamPrefixes = {
    L"/viewer_id=",
    L"/onetime_token=",
    L"/open_id=",
    L"/pf_access_token=",
};

bool StartsWithInsensitive(std::wstring_view text, std::wstring_view prefix) {
    if (text.size() < prefix.size()) return false;
    for (size_t i = 0; i < prefix.size(); ++i) {
        if (std::towlower(text[i]) != std::towlower(prefix[i])) return false;
    }
    return true;
}

std::wstring QuoteIfNeeded(std::wstring_view arg) {
    if (arg.find_first_of(L" \t") == std::wstring_view::npos) {
        return std::wstring(arg);
    }
    std::wstring out;
    out.reserve(arg.size() + 2);
    out.push_back(L'"');
    out.append(arg);
    out.push_back(L'"');
    return out;
}

struct ExtractedArgs {
    std::wstring commandArgs;
    int matchedCount = 0;
};

ExtractedArgs ExtractDmmArguments() {
    ExtractedArgs result;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return result;

    std::array<std::wstring_view, kDmmParamPrefixes.size()> matched{};
    for (int i = 1; i < argc; ++i) {
        if (!argv[i]) continue;
        const std::wstring_view arg(argv[i]);
        for (size_t k = 0; k < kDmmParamPrefixes.size(); ++k) {
            if (!matched[k].empty()) continue;
            const std::wstring_view prefix = kDmmParamPrefixes[k];
            if (StartsWithInsensitive(arg, prefix) && arg.size() > prefix.size()) {
                matched[k] = arg;
                ++result.matchedCount;
                break;
            }
        }
    }

    for (std::wstring_view arg : matched) {
        if (arg.empty()) continue;
        if (!result.commandArgs.empty()) result.commandArgs.push_back(L' ');
        result.commandArgs.append(QuoteIfNeeded(arg));
    }

    LocalFree(argv);
    return result;
}

std::filesystem::path GetExePath() {
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        const DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (len == 0) return {};
        if (len < buf.size()) {
            buf.resize(len);
            return std::filesystem::path(buf);
        }
        if (buf.size() >= 32768) return {};
        buf.resize(buf.size() * 2);
    }
}

std::filesystem::path ResolveShortcutPath(Config::Enums::DmmShortcutMode mode, const std::filesystem::path& exeDir) {
    if (mode == Config::Enums::DmmShortcutMode::GameDir) {
        return exeDir / kShortcutName;
    }
    if (mode == Config::Enums::DmmShortcutMode::Desktop) {
        PWSTR desktopRaw = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Desktop, 0, nullptr, &desktopRaw)) && desktopRaw) {
            std::filesystem::path path(desktopRaw);
            CoTaskMemFree(desktopRaw);
            return path / kShortcutName;
        }
    }
    return {};
}

bool WriteShortcut(
    const std::filesystem::path& lnkPath,
    const std::filesystem::path& exePath,
    const std::filesystem::path& workingDir,
    const std::wstring& args
) {
    const HRESULT initHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool needUninit = SUCCEEDED(initHr);
    if (FAILED(initHr) && initHr != RPC_E_CHANGED_MODE) {
        return false;
    }

    bool saved = false;
    {
        Microsoft::WRL::ComPtr<IShellLinkW> shellLink;
        HRESULT hr = CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&shellLink));
        if (SUCCEEDED(hr) && shellLink) {
            hr = shellLink->SetPath(exePath.c_str());
            if (SUCCEEDED(hr)) hr = shellLink->SetArguments(args.c_str());
            if (SUCCEEDED(hr)) hr = shellLink->SetWorkingDirectory(workingDir.c_str());
            if (SUCCEEDED(hr)) hr = shellLink->SetIconLocation(exePath.c_str(), 0);
            if (SUCCEEDED(hr)) {
                Microsoft::WRL::ComPtr<IPersistFile> persistFile;
                hr = shellLink.As(&persistFile);
                if (SUCCEEDED(hr) && persistFile) {
                    hr = persistFile->Save(lnkPath.c_str(), TRUE);
                    saved = SUCCEEDED(hr);
                }
            }
        }
    }

    if (needUninit) CoUninitialize();
    return saved;
}

Config::Enums::DmmShortcutMode lastAppliedMode = Config::Enums::DmmShortcutMode::Disabled;

void UpdateDmmShortcut(bool force) {
    using Mode = Config::Enums::DmmShortcutMode;
    const Mode mode = Config::DmmShortcutMode;
    if (!Config::enabled || mode == Mode::Disabled) {
        lastAppliedMode = Mode::Disabled;
        return;
    }
    if (!force && mode == lastAppliedMode) return;

    const ExtractedArgs extracted = ExtractDmmArguments();
    if (extracted.matchedCount == 0) {
        lastAppliedMode = mode;
        return;
    }

    const std::filesystem::path exePath = GetExePath();
    if (exePath.empty()) {
        log_write<kLog>(L"[dmm_shortcut] Failed to resolve executable path\n");
        return;
    }
    const std::filesystem::path exeDir = exePath.parent_path();
    const std::filesystem::path lnkPath = ResolveShortcutPath(mode, exeDir);
    if (lnkPath.empty()) {
        log_write<kLog>(L"[dmm_shortcut] Failed to resolve shortcut destination path\n");
        return;
    }

    const wchar_t* destLabel = (mode == Mode::Desktop) ? L"desktop" : L"game_dir";
    if (WriteShortcut(lnkPath, exePath, exeDir, extracted.commandArgs)) {
        lastAppliedMode = mode;
        log_write<kLog>(
            L"[dmm_shortcut] Updated {} ({}, {} DMM param(s))\n",
            kShortcutName, destLabel, extracted.matchedCount
        );
    } else {
        log_write<kLog>(
            L"[dmm_shortcut] Failed to write {} ({})\n",
            kShortcutName, destLabel
        );
    }
}

void InitDmmShortcut() {
    HookEngine::ConfigChanged.subscribe([] { UpdateDmmShortcut(false); });
    UpdateDmmShortcut(true);
}

AutoInit _initDmmShortcut{&InitDmmShortcut};

} // namespace
