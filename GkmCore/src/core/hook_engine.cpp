/**
 * @file hook_engine.cpp
 * @brief Startup lifecycle orchestration, asynchronous IL2CPP bootstrap, and Win32 WndProc dispatcher.
 *
 * Key Mechanisms:
 * - Early IL2CPP Bootstrap: Intercepts SetWindowLongPtrW when GameAssembly subclasses WndProc,
 *   capturing the main HWND and spawning background IL2CPP init/resolution without blocking window creation.
 * - Non-Fatal Failure Guard: Shows a user dialog if il2cpp::Init fails or >= 3 resolution/hook errors
 *   occur, allowing the host game to continue safely instead of terminating the process.
 * - Centralized WndProc: Subclasses GameWndProcHook to route message filters, hotkeys, window resize,
 *   config reloads, and shutdown notifications.
 */

#include "core/hook_engine.hpp"
#include "core/hook_registry.hpp"
#include "core/config/main.hpp"
#include "core/plugin/plugin_manager.hpp"
#include "core/util/event.hpp"
#include "core/util/lang.hpp"
#include "core/util/log.hpp"
#include "core/util/platform.hpp"
#include "core/util/startup_probe.hpp"
#include "core/util/version.hpp"
#include "il2cpp/api.hpp"
#include "il2cpp/resolve.hpp"
#include "view/common/overlay_runtime.hpp"
#include "view/config/host.hpp"
#include "view/dialog/notify_dialog.hpp"

#include <atomic>
#include <format>
#include <string>
#include <vector>

namespace {

// ==================== Constants & Types ====================

constexpr bool kLog = true;
constexpr UINT WM_APP_APPLY_CONFIG = WM_APP + 1;

// ==================== Internal State ====================

int configParseFailures = 0;
int dllMainFailures = 0;
bool bootEnabled = false;
std::atomic<bool> resolveFailAlerted{false};
std::atomic<bool> gaPreallocated{false};

// ==================== Hook Declarations & Orig ====================

HMODULE WINAPI LoadLibraryExW_Hook(LPCWSTR lpLibFileName, HANDLE hFile, DWORD dwFlags);
decltype(&LoadLibraryExW_Hook) LoadLibraryExW_Orig = nullptr;

LONG_PTR WINAPI SetWindowLongPtrW_Hook(HWND hWnd, int nIndex, LONG_PTR dwNewLong);
decltype(&SetWindowLongPtrW_Hook) SetWindowLongPtrW_Orig = nullptr;

WNDPROC UnityWndProc_Orig = nullptr;
WNDPROC GameWndProc_Orig = nullptr;

// Function-local statics avoid static init order issues during CRT init.
HookEngine::ResizeSink& ResizeSinkSlot() {
    static HookEngine::ResizeSink slot = nullptr;
    return slot;
}

std::vector<HookEngine::WindowAttachedSink>& WindowAttachedSinks() {
    static std::vector<HookEngine::WindowAttachedSink> sinks;
    return sinks;
}

std::vector<HookEngine::MessageFilter>& MessageFilters() {
    static std::vector<HookEngine::MessageFilter> filters;
    return filters;
}

// ==================== Auto Registration ====================

void* ResolveLoadLibraryExW();

AutoHookNative _regLoadLibraryExW{
    "LoadLibraryExW", NativeHookPhase::DllMain, &ResolveLoadLibraryExW, LoadLibraryExW_Hook, &LoadLibraryExW_Orig,
};

// Earliest signal that the game window exists; must install in DllMain phase.
AutoHookNative _regSetWindowLongPtrW{
    "SetWindowLongPtrW", NativeHookPhase::DllMain, &SetWindowLongPtrW, SetWindowLongPtrW_Hook, &SetWindowLongPtrW_Orig,
};

// ==================== Implementation & Slices ====================

// -------------------- Message Dispatcher --------------------

LRESULT CALLBACK GameWndProcHook(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    if (!bootEnabled) {
        if (D2dUI::OverlayRuntime::HandleGameWindowMessage(uMsg, wParam, lParam)) return 0;

        if ((uMsg == WM_KEYDOWN || uMsg == WM_SYSKEYDOWN) && !(lParam & (1LL << 30)) && wParam == VK_F12) {
            if (GetKeyState(VK_CONTROL) & 0x8000) {
                ConfigWindow_Open();
            } else {
                NotifyDialog::ShowNotice(Lang::Text::NoticeTitleSettings, Lang::Text::NoticeSettingsDisabled, Lang::Text::Ok);
            }
        } else if (uMsg == WM_DESTROY) {
            HookEngine::Shutdown(false);
        }

        WNDPROC target = GameWndProc_Orig ? GameWndProc_Orig : UnityWndProc_Orig;
        return CallWindowProcW(target, hWnd, uMsg, wParam, lParam);
    }

    if (EventsFrozen()) {
        for (auto filter : MessageFilters()) {
            if (filter(uMsg, wParam, lParam)) return 0;
        }
    }

    switch (uMsg) {
    // F10 (and every Alt combination) arrives as WM_SYSKEYDOWN, not WM_KEYDOWN.
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN: {
        const KeyEvent e{
            .key = wParam,
            .keyInfo = lParam,
            .isRepeat = (lParam & (1LL << 30)) != 0,
            .ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0,
            .shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0,
            .alt = (GetKeyState(VK_MENU) & 0x8000) != 0,
        };
        HookEngine::KeyDown.publish(e);
        break;
    }
    case WM_APP_APPLY_CONFIG:
        HookEngine::ConfigChanged.publish();
        return 0;
    case WM_DESTROY:
        HookEngine::Shutdown(false);
        break;
    case WM_MOVE:
        HookEngine::WindowGeometryChanged.publish();
        break;
    case WM_SIZE:
        if (bootEnabled && wParam != SIZE_MINIMIZED) {
            if (auto sink = ResizeSinkSlot()) {
                sink(LOWORD(lParam), HIWORD(lParam));
            }
        }
        HookEngine::WindowGeometryChanged.publish();
        break;
    case WM_DPICHANGED:
        HookEngine::WindowGeometryChanged.publish();
        break;
    default:
        break;
    }

    WNDPROC target = GameWndProc_Orig ? GameWndProc_Orig : UnityWndProc_Orig;
    return CallWindowProcW(target, hWnd, uMsg, wParam, lParam);
}

// -------------------- Startup & Asynchronous IL2CPP Init --------------------

void ShowRestartNotice(std::wstring_view title, std::wstring_view message, std::wstring_view warning = {}) {
    NotifyDialog::ShowConfirm(title, message, warning, RestartGame, Lang::Text::RestartNow, Lang::Text::Ok);
}

uintptr_t CalcModuleMidpoint(HMODULE mod, size_t* sizeOut = nullptr) {
    const auto base = reinterpret_cast<uintptr_t>(mod);
    if (!base) return 0;
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return base;
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + static_cast<uintptr_t>(dos->e_lfanew));
    if (nt->Signature != IMAGE_NT_SIGNATURE) return base;
    const size_t imgSize = nt->OptionalHeader.SizeOfImage;
    if (sizeOut) *sizeOut = imgSize;
    return base + imgSize / 2;
}

void TryPreallocateGameAssembly(HMODULE mod) {
    if (!mod || gaPreallocated.load(std::memory_order_acquire)) return;
    if (gaPreallocated.exchange(true, std::memory_order_acq_rel)) return;

    size_t imgSize = 0;
    const uintptr_t midpoint = CalcModuleMidpoint(mod, &imgSize);
    constexpr unsigned int kPreallocBlocks = 3; // 3 * 63 = 189 trampoline slots
    const unsigned int allocated = Hooks::PreallocateNear(reinterpret_cast<void*>(midpoint), kPreallocBlocks);
    log_write<kLog>(
        L"[hook] Preallocated {} MinHook block(s) for GameAssembly ({:p}, size=0x{:x})\n", allocated,
        static_cast<void*>(mod), imgSize
    );
}

void* ResolveLoadLibraryExW() {
    if (const HMODULE kb = GetModuleHandleW(L"kernelbase.dll")) {
        if (void* const fn = reinterpret_cast<void*>(GetProcAddress(kb, "LoadLibraryExW"))) {
            return fn;
        }
    }
    return reinterpret_cast<void*>(&LoadLibraryExW);
}

HMODULE WINAPI LoadLibraryExW_Hook(LPCWSTR lpLibFileName, HANDLE hFile, DWORD dwFlags) {
    const HMODULE mod = LoadLibraryExW_Orig(lpLibFileName, hFile, dwFlags);
    if (bootEnabled && mod && !gaPreallocated.load(std::memory_order_acquire) &&
        !(dwFlags & (LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_DATAFILE_EXCLUSIVE | LOAD_LIBRARY_AS_IMAGE_RESOURCE))) {
        if (mod == GetModuleHandleW(L"GameAssembly.dll")) {
            TryPreallocateGameAssembly(mod);
            StartupProbe::Arm(mod);
        }
    }
    return mod;
}

void OnResolveFail(const char* name) {
    if (resolveFailAlerted.exchange(true, std::memory_order_acq_rel)) return;
    log_write<kLog>("[hook] first unresolved invocation: {}\n", name ? name : "(null)");
    NotifyDialog::ShowNotice(
        Lang::Text::NoticeTitleInitFailed, Lang::Text::NoticeMethodResolutionFailed, Lang::Text::Ok
    );
}

void LaunchUnityResolveAsync() {
    static bool started = false;
    if (started) return;
    started = true;

    log_write<kLog>(L"[hook] Spawning IL2CPP init thread\n");
    HANDLE hThread = CreateThread(
        nullptr, 0,
        [](LPVOID) -> DWORD {
            il2cpp::SetResolveFailHandler(OnResolveFail);

            HMODULE hGA = GetGameAssembly();
            TryPreallocateGameAssembly(hGA);
            if (!il2cpp::Init(hGA)) {
                ShowRestartNotice(Lang::Text::NoticeTitleInitFailed, Lang::Text::NoticeHookMayBeOutdated);
                FreezeEvents();
                return 0;
            }

            const il2cpp::ResolveReport resolved = il2cpp::ResolveAll();
            const int nativeFailures = Hooks::InstallNative(NativeHookPhase::Deferred);
            const int hookFailures = Hooks::InstallDeferred();
            const int installFailures = dllMainFailures + nativeFailures + hookFailures;
            const int totalFailures = resolved.errors + installFailures;

            if (totalFailures >= 3) {
                if (resolved.errors > 0) {
                    ShowRestartNotice(Lang::Text::NoticeTitleInitFailed, Lang::Text::NoticeHookMayBeOutdated);
                } else {
                    const std::wstring warning = Lang::IsChinese()
                        ? std::format(
                              L"共有 {} 个 Hook 安装失败（{}）", installFailures,
                              Config::logEnabled ? L"请查看调试日志了解详情" : L"开启调试日志可查看详细原因"
                          )
                        : std::format(
                              L"{} hooks failed to install ({})", installFailures,
                              Config::logEnabled ? L"check the debug log for details" : L"enable debug log for details"
                          );
                    ShowRestartNotice(
                        Lang::Text::NoticeTitleHookAttachFailed, Lang::Text::NoticeHookAttachFailed, warning
                    );
                }
            } else if (configParseFailures > 0) {
                NotifyDialog::ShowNotice(
                    Lang::Text::NoticeTitleConfigCorrupted, Lang::Text::NoticeConfigCorrupted, Lang::Text::Ok
                );
            }

            FreezeEvents();
            log_write<kLog>(L"[hook] All hooks installed.\n");
            return 0;
        },
        nullptr, 0, nullptr
    );

    if (hThread) {
        CloseHandle(hThread);
    } else {
        log_write<kLog>(L"[hook] CreateThread failed: {}\n", GetLastError());
    }
}

// -------------------- Win32 Window Hook --------------------

LONG_PTR WINAPI SetWindowLongPtrW_Hook(HWND hWnd, int nIndex, LONG_PTR dwNewLong) {
    if (nIndex != GWLP_WNDPROC) {
        return SetWindowLongPtrW_Orig(hWnd, nIndex, dwNewLong);
    }
    if (!IsCallerModule(reinterpret_cast<void*>(dwNewLong), L"GameAssembly.dll")) {
        return SetWindowLongPtrW_Orig(hWnd, nIndex, dwNewLong);
    }
    if (!StartupProbe::TryClaimWindowAttach()) {
        return SetWindowLongPtrW_Orig(hWnd, nIndex, dwNewLong);
    }

    const LONG_PTR prev = SetWindowLongPtrW_Orig(hWnd, nIndex, reinterpret_cast<LONG_PTR>(GameWndProcHook));
    if (reinterpret_cast<WNDPROC>(prev) != GameWndProcHook) {
        UnityWndProc_Orig = reinterpret_cast<WNDPROC>(prev);
    }
    GameWndProc_Orig = reinterpret_cast<WNDPROC>(dwNewLong);
    SetHWnd(hWnd);
    log_write<kLog>(
        L"[hook] SetWindowLongPtrW Trigger: Unity={:p}, Game={:p}\n", reinterpret_cast<void*>(UnityWndProc_Orig),
        reinterpret_cast<void*>(GameWndProc_Orig)
    );

    if (bootEnabled) {
        for (auto sink : WindowAttachedSinks()) {
            sink();
        }
        RECT clientRect;
        if (auto sink = ResizeSinkSlot(); sink && GetClientRect(hWnd, &clientRect)) {
            const RectSize clientSize = GetRectSize(clientRect);
            sink(clientSize.width, clientSize.height);
        }
        LaunchUnityResolveAsync();
    } else {
        log_write<kLog>(L"[hook] Hook disabled by config (enabled=false)\n");
    }
    return prev;
}

} // namespace

// ==================== Public API ====================

void HookEngine::SetResizeSink(ResizeSink fn) {
    ResizeSinkSlot() = fn;
}

void HookEngine::AddWindowAttachedSink(WindowAttachedSink fn) {
    if (fn) WindowAttachedSinks().push_back(fn);
}

void HookEngine::AddMessageFilter(MessageFilter fn) {
    if (!fn) return;
    if (EventsFrozen()) {
        log_write<kLog>(L"[hook] AddMessageFilter after freeze — ignored\n");
        return;
    }
    MessageFilters().push_back(fn);
}

void HookEngine::Init() {
    configParseFailures = Config::LoadConfig();
    bootEnabled = Config::enabled;
    log_init(Config::logEnabled);
    if (!Hooks::Initialize()) return;
    if (!bootEnabled) {
        dllMainFailures = Hooks::InstallNative(NativeHookPhase::DllMain, "SetWindowLongPtrW");
        return;
    }
    dllMainFailures = Hooks::InstallNative(NativeHookPhase::DllMain);
}

void HookEngine::Shutdown(bool isProcessTerminate) {
    StartupProbe::Shutdown(isProcessTerminate);
    Version::Shutdown(isProcessTerminate);
    NotifyDialog::Shutdown(isProcessTerminate);
    PluginManager::Shutdown(isProcessTerminate);
    if (!bootEnabled) {
        D2dUI::OverlayRuntime::Shutdown(isProcessTerminate);
    }
    ShutdownRequested.publish(isProcessTerminate);
}

void HookEngine::NotifyConfigChanged() {
    HWND hwnd = GetHWnd();
    if (hwnd && IsWindow(hwnd)) {
        PostMessageW(hwnd, WM_APP_APPLY_CONFIG, 0, 0);
    }
}
