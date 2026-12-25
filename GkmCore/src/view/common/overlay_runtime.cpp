/**
 * @file overlay_runtime.cpp
 * @brief Shared high-priority UI thread, waitable animation loop, and Z-order runtime for D2D overlays.
 *
 * Key Mechanisms:
 * - Single MMCSS UI Thread: Hosts LiveBar, Camera, Footer, and Config DCompHudWindows on one shared
 *   Per-Monitor-V2 DPI-aware thread with power throttling disabled.
 * - Multiplexed Animation Loop: Waits on all tracked DCompHudWindow waitable timers via
 *   MsgWaitForMultipleObjectsEx alongside Win32 messages and posted UI tasks.
 * - Unified Geometry & Foreground Sync: Broadcasts WindowGeometryChanged reanchoring and
 *   EVENT_SYSTEM_FOREGROUND / WM_ACTIVATEAPP Z-order updates across every visible D2D window.
 */

#include "view/common/overlay_runtime.hpp"

#include "core/config/main.hpp"
#include "core/hook_engine.hpp"
#include "core/hook_registry.hpp"
#include "core/util/log.hpp"
#include "core/util/platform.hpp"

#include <avrt.h>

#include <algorithm>
#include <atomic>
#include <deque>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>

namespace D2dUI::OverlayRuntime {
namespace {

constexpr bool kLog = true;
constexpr wchar_t kDispatchClassName[] = L"GkmD2dSharedOverlayDispatchClass";
constexpr UINT kMsgRunTasks = WM_APP + 90;
constexpr UINT kMsgReanchor = WM_APP + 91;
constexpr UINT kMsgSyncZOrder = WM_APP + 92;
constexpr UINT kMsgRunMainThreadTasks = WM_APP + 93;

std::mutex lifecycleMutex;
HANDLE uiThread = nullptr;
HANDLE readyEvent = nullptr;
std::atomic<HWND> dispatchHwnd{nullptr};
std::atomic<bool> started{false};
std::atomic<bool> shuttingDown{false};

std::mutex taskMutex;
std::deque<std::function<void()>> taskQueue;

std::mutex mainTaskMutex;
std::deque<std::function<void()>> mainTaskQueue;

std::mutex hookMutex;
std::vector<std::function<void()>> uiShutdownHooks;
std::vector<std::function<void()>> processTerminateHooks;

std::mutex themeMutex;
AccentTheme sharedTheme = AccentTheme::Cyan;
uint64_t nextThemeToken = 1;
std::vector<std::pair<uint64_t, std::function<void(AccentTheme)>>> themeListeners;

// UI-thread-only state
std::vector<DCompHudWindow*> trackedWindows;
std::unordered_map<UINT_PTR, std::function<void()>> uiTimers;
HWINEVENTHOOK foregroundHook = nullptr;

AccentTheme AccentThemeFromConfig() {
    return Config::UIAccentTheme;
}

void DrainTasksOnUIThread() {
    std::deque<std::function<void()>> batch;
    {
        std::scoped_lock lock(taskMutex);
        batch.swap(taskQueue);
    }
    for (auto& fn : batch) {
        if (fn) fn();
    }
}

void DrainMainThreadTasks() {
    std::deque<std::function<void()>> batch;
    {
        std::scoped_lock lock(mainTaskMutex);
        batch.swap(mainTaskQueue);
    }
    for (auto& fn : batch) {
        if (fn) fn();
    }
}

void CALLBACK OnForegroundWinEvent(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD) {
    if (HWND hwnd = dispatchHwnd.load(std::memory_order_acquire)) {
        PostMessageW(hwnd, kMsgSyncZOrder, 0, 0);
    }
}

LRESULT CALLBACK DispatchWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case kMsgRunTasks:
        DrainTasksOnUIThread();
        return 0;

    case kMsgReanchor:
        for (auto* win : trackedWindows) {
            if (win && win->IsVisible()) {
                win->Reanchor(false);
            }
        }
        return 0;

    case kMsgSyncZOrder:
        for (auto* win : trackedWindows) {
            if (win && win->IsVisible()) {
                win->SyncZOrder();
            }
        }
        return 0;

    case WM_TIMER: {
        const auto it = uiTimers.find(static_cast<UINT_PTR>(wParam));
        if (it != uiTimers.end() && it->second) {
            auto cb = it->second;
            cb();
            return 0;
        }
        break;
    }

    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;

    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

DWORD WINAPI UIThreadProc(LPVOID) {
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);

    THREAD_POWER_THROTTLING_STATE throttling{};
    throttling.Version = THREAD_POWER_THROTTLING_CURRENT_VERSION;
    throttling.ControlMask = THREAD_POWER_THROTTLING_EXECUTION_SPEED;
    throttling.StateMask = 0;
    SetThreadInformation(GetCurrentThread(), ThreadPowerThrottling, &throttling, sizeof(throttling));

    DWORD mmcssTaskIndex = 0;
    HANDLE mmcssHandle = AvSetMmThreadCharacteristicsW(L"Games", &mmcssTaskIndex);
    if (mmcssHandle) {
        AvSetMmThreadPriority(mmcssHandle, AVRT_PRIORITY_HIGH);
    }

    HINSTANCE modInst = moduleHandle ? moduleHandle : GetModuleHandleW(nullptr);
    WNDCLASSW wc{};
    wc.lpfnWndProc = DispatchWndProc;
    wc.hInstance = modInst;
    wc.lpszClassName = kDispatchClassName;
    RegisterClassW(&wc);

    HWND hwnd = CreateWindowExW(0, kDispatchClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, modInst, nullptr);
    dispatchHwnd.store(hwnd, std::memory_order_release);

    foregroundHook = SetWinEventHook(
        EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, OnForegroundWinEvent, 0, 0, WINEVENT_OUTOFCONTEXT
    );

    if (readyEvent) {
        SetEvent(readyEvent);
    }

    bool running = true;
    while (running) {
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                running = false;
                break;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (!running) break;

        DrainTasksOnUIThread();

        HANDLE waitHandles[MAXIMUM_WAIT_OBJECTS]{};
        DCompHudWindow* waitOwners[MAXIMUM_WAIT_OBJECTS]{};
        DWORD count = 0;
        for (auto* win : trackedWindows) {
            if (win && win->AnimTimerHandle() && count < MAXIMUM_WAIT_OBJECTS - 1) {
                waitHandles[count] = win->AnimTimerHandle();
                waitOwners[count] = win;
                ++count;
            }
        }

        const DWORD waitRes = MsgWaitForMultipleObjectsEx(
            count, count > 0 ? waitHandles : nullptr, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE
        );

        if (waitRes >= WAIT_OBJECT_0 && waitRes < WAIT_OBJECT_0 + count) {
            const DWORD idx = waitRes - WAIT_OBJECT_0;
            if (waitOwners[idx]) {
                waitOwners[idx]->TickAnimation();
            }
        } else if (waitRes == WAIT_FAILED) {
            break;
        }
    }

    if (foregroundHook) {
        UnhookWinEvent(foregroundHook);
        foregroundHook = nullptr;
    }

    for (auto& [id, cb] : uiTimers) {
        (void)cb;
        if (hwnd) KillTimer(hwnd, id);
    }
    uiTimers.clear();

    std::vector<std::function<void()>> hooks;
    {
        std::scoped_lock lock(hookMutex);
        hooks.swap(uiShutdownHooks);
    }
    for (auto& fn : hooks) {
        if (fn) fn();
    }
    trackedWindows.clear();

    HWND dHwnd = dispatchHwnd.exchange(nullptr, std::memory_order_acq_rel);
    if (dHwnd && IsWindow(dHwnd)) {
        DestroyWindow(dHwnd);
    }
    if (mmcssHandle) {
        AvRevertMmThreadCharacteristics(mmcssHandle);
    }
    return 0;
}

bool GameWindowMessageFilter(UINT message, WPARAM, LPARAM) {
    if (message == kMsgRunMainThreadTasks) {
        DrainMainThreadTasks();
        return true;
    }
    if (message == WM_ACTIVATEAPP) {
        HWND hwnd = dispatchHwnd.load(std::memory_order_acquire);
        if (hwnd) {
            PostMessageW(hwnd, kMsgSyncZOrder, 0, 0);
        }
    }
    return false;
}

void ShutdownRuntime(bool isProcessTerminate) {
    shuttingDown.store(true, std::memory_order_release);

    if (isProcessTerminate) {
        std::vector<std::function<void()>> termHooks;
        if (std::unique_lock lock(hookMutex, std::try_to_lock); lock.owns_lock()) {
            termHooks.swap(processTerminateHooks);
        }
        for (auto& fn : termHooks) {
            if (fn) fn();
        }
        if (uiThread) {
            CloseHandle(uiThread);
            uiThread = nullptr;
        }
        if (readyEvent) {
            CloseHandle(readyEvent);
            readyEvent = nullptr;
        }
        return;
    }

    HWND hwnd = dispatchHwnd.load(std::memory_order_acquire);
    if (hwnd && IsWindow(hwnd)) {
        PostMessageW(hwnd, WM_CLOSE, 0, 0);
    }
    HANDLE threadHandle = nullptr;
    {
        std::scoped_lock lock(lifecycleMutex);
        threadHandle = uiThread;
        uiThread = nullptr;
    }
    if (threadHandle) {
        WaitForSingleObject(threadHandle, 3000);
        CloseHandle(threadHandle);
    }
    if (readyEvent) {
        CloseHandle(readyEvent);
        readyEvent = nullptr;
    }
    {
        std::scoped_lock lock(mainTaskMutex);
        mainTaskQueue.clear();
    }
}

AutoInit _initSharedD2dRuntime{[] {
    HookEngine::AddMessageFilter(GameWindowMessageFilter);

    HookEngine::WindowGeometryChanged.subscribe([] {
        if (!started.load(std::memory_order_acquire)) return;
        if (HWND hwnd = dispatchHwnd.load(std::memory_order_acquire)) {
            PostMessageW(hwnd, kMsgReanchor, 0, 0);
        }
    });

    HookEngine::ConfigChanged.subscribe([] { SetAccentTheme(AccentThemeFromConfig()); });

    HookEngine::ShutdownRequested.subscribe([](bool isProcessTerminate) { ShutdownRuntime(isProcessTerminate); });
}};

} // namespace

bool EnsureStarted() {
    std::scoped_lock lock(lifecycleMutex);
    if (shuttingDown.load(std::memory_order_acquire)) return false;
    if (started.load(std::memory_order_acquire) && dispatchHwnd.load(std::memory_order_acquire)) {
        return true;
    }
    {
        std::scoped_lock themeLock(themeMutex);
        sharedTheme = AccentThemeFromConfig();
    }

    if (!readyEvent) {
        readyEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    } else {
        ResetEvent(readyEvent);
    }

    uiThread = CreateThread(nullptr, 0, UIThreadProc, nullptr, 0, nullptr);
    if (!uiThread) {
        log_write<kLog>(L"[d2d_runtime] Failed to spawn shared UI thread\n");
        return false;
    }
    if (readyEvent) {
        WaitForSingleObject(readyEvent, 3000);
    }
    const bool ok = dispatchHwnd.load(std::memory_order_acquire) != nullptr;
    started.store(ok, std::memory_order_release);
    return ok;
}

bool IsShuttingDown() {
    return shuttingDown.load(std::memory_order_acquire);
}

bool HandleGameWindowMessage(UINT message, WPARAM wParam, LPARAM lParam) {
    return GameWindowMessageFilter(message, wParam, lParam);
}

void Shutdown(bool isProcessTerminate) {
    ShutdownRuntime(isProcessTerminate);
}

void PostTask(std::function<void()> task) {
    if (!task || !EnsureStarted()) return;
    {
        std::scoped_lock lock(taskMutex);
        taskQueue.push_back(std::move(task));
    }
    HWND hwnd = dispatchHwnd.load(std::memory_order_acquire);
    if (hwnd && IsWindow(hwnd)) {
        PostMessageW(hwnd, kMsgRunTasks, 0, 0);
    }
}

void PostMainThreadTask(std::function<void()> task) {
    if (!task || IsShuttingDown()) return;
    HWND gameHwnd = GetHWnd();
    if (!gameHwnd || !IsWindow(gameHwnd)) return;
    {
        std::scoped_lock lock(mainTaskMutex);
        mainTaskQueue.push_back(std::move(task));
    }
    PostMessageW(gameHwnd, kMsgRunMainThreadTasks, 0, 0);
}

void TrackWindow(DCompHudWindow* window) {
    if (!window) return;
    if (!std::ranges::contains(trackedWindows, window)) {
        trackedWindows.push_back(window);
    }
}

void UntrackWindow(DCompHudWindow* window) {
    std::erase(trackedWindows, window);
}

void StartTimer(UINT_PTR id, UINT intervalMs, std::function<void()> callback) {
    HWND hwnd = dispatchHwnd.load(std::memory_order_acquire);
    if (!hwnd) return;
    uiTimers[id] = std::move(callback);
    SetTimer(hwnd, id, intervalMs, nullptr);
}

void StopTimer(UINT_PTR id) {
    uiTimers.erase(id);
    HWND hwnd = dispatchHwnd.load(std::memory_order_acquire);
    if (hwnd && IsWindow(hwnd)) {
        KillTimer(hwnd, id);
    }
}

void AddUIShutdownHook(std::function<void()> fn) {
    if (!fn) return;
    std::scoped_lock lock(hookMutex);
    uiShutdownHooks.push_back(std::move(fn));
}

void AddProcessTerminateHook(std::function<void()> fn) {
    if (!fn) return;
    std::scoped_lock lock(hookMutex);
    processTerminateHooks.push_back(std::move(fn));
}

AccentTheme GetAccentTheme() {
    std::scoped_lock lock(themeMutex);
    return sharedTheme;
}

void SetAccentTheme(AccentTheme theme) {
    std::vector<std::function<void(AccentTheme)>> copy;
    {
        std::scoped_lock lock(themeMutex);
        if (sharedTheme == theme) return;
        sharedTheme = theme;
        for (const auto& [id, cb] : themeListeners) {
            (void)id;
            if (cb) copy.push_back(cb);
        }
    }
    for (const auto& cb : copy) {
        cb(theme);
    }
}

uint64_t SubscribeThemeChanged(std::function<void(AccentTheme)> fn) {
    std::scoped_lock lock(themeMutex);
    const uint64_t id = nextThemeToken++;
    themeListeners.emplace_back(id, std::move(fn));
    return id;
}

void UnsubscribeThemeChanged(uint64_t token) {
    std::scoped_lock lock(themeMutex);
    std::erase_if(themeListeners, [token](const auto& pair) { return pair.first == token; });
}

} // namespace D2dUI::OverlayRuntime
