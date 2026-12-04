/**
 * @file notify_dialog.cpp
 * @brief Non-blocking dialog facade running PromptDialog on a dedicated UI thread.
 *
 * Key Mechanisms:
 * - Dedicated Thread Message Loop: Owns PromptDialog and its DComp window off the game thread
 *   so animations and input remain responsive even while the game thread is busy.
 */

#include "notify_dialog.hpp"
#include "prompt_dialog.hpp"

#include "core/hook_engine.hpp"
#include "core/hook_registry.hpp"
#include "core/util/log.hpp"
#include "core/util/platform.hpp"

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

namespace NotifyDialog {
namespace {

// ==================== Constants & Types ====================

struct DialogRequest {
    PromptDialogProps props;
    std::function<void()> onConfirm;
};

constexpr UINT WM_APP_DIALOG_SHOW = WM_APP + 3;
constexpr UINT WM_APP_DIALOG_HIDE = WM_APP + 4;
constexpr UINT WM_APP_DIALOG_SYNC = WM_APP + 5;

// ==================== Internal State ====================

std::mutex threadMutex;
std::mutex stateMutex;
std::thread dialogThread;
std::atomic<DWORD> dialogThreadId{0};
std::atomic<bool> threadRunning{false};
std::atomic<bool> dialogVisible{false};
std::atomic<bool> shuttingDown{false};

// ==================== Implementation & Slices ====================

void DialogThreadProc(HANDLE readyEvent) {
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    HWND host = GetHWnd();
    if (!host || !IsWindow(host)) {
        log_write<true>(L"[notify] dialog thread: no host window, exiting\n");
        threadRunning.store(false, std::memory_order_release);
        if (readyEvent) SetEvent(readyEvent);
        return;
    }

    PromptDialog dialog(host);
    if (!dialog.IsValid()) {
        log_write<true>(L"[notify] dialog thread: failed to initialize overlay, exiting\n");
        threadRunning.store(false, std::memory_order_release);
        if (readyEvent) SetEvent(readyEvent);
        return;
    }

    // Force Win32 message queue creation before signaling readiness to PostThreadMessageW callers.
    MSG msg{};
    PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
    bool shouldExit = false;
    {
        std::scoped_lock stateLock(stateMutex);
        if (shuttingDown.load(std::memory_order_acquire)) {
            shouldExit = true;
        } else {
            dialogThreadId.store(GetCurrentThreadId(), std::memory_order_release);
        }
    }
    if (readyEvent) SetEvent(readyEvent);
    if (shouldExit) {
        threadRunning.store(false, std::memory_order_release);
        return;
    }
    log_write<true>(L"[notify] dialog thread ready\n");

    while (GetMessageW(&msg, nullptr, 0, 0)) {
        if (msg.message == WM_APP_DIALOG_SHOW) {
            auto* req = reinterpret_cast<DialogRequest*>(msg.lParam);
            dialog.events = {};
            dialog.events.onConfirm = [&dialog, cb = std::move(req->onConfirm)] {
                dialogVisible.store(false, std::memory_order_release);
                if (cb) cb();
                dialog.Hide();
            };
            dialog.events.onCancel = [&dialog] {
                dialogVisible.store(false, std::memory_order_release);
                dialog.Hide();
            };
            dialog.events.onClose = [&dialog] {
                dialogVisible.store(false, std::memory_order_release);
                dialog.Hide();
            };
            dialog.Show(req->props);
            dialogVisible.store(dialog.IsVisible(), std::memory_order_release);
            delete req;
        } else if (msg.message == WM_APP_DIALOG_HIDE) {
            dialogVisible.store(false, std::memory_order_release);
            dialog.Hide();
        } else if (msg.message == WM_APP_DIALOG_SYNC) {
            dialog.SyncAnchor();
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    MSG leftover{};
    while (PeekMessageW(&leftover, nullptr, WM_APP_DIALOG_SHOW, WM_APP_DIALOG_SHOW, PM_REMOVE)) {
        delete reinterpret_cast<DialogRequest*>(leftover.lParam);
    }

    {
        std::scoped_lock stateLock(stateMutex);
        dialogThreadId.store(0, std::memory_order_release);
    }
    threadRunning.store(false, std::memory_order_release);
}

void EnsureThread() {
    std::scoped_lock lock(threadMutex);
    if (shuttingDown.load(std::memory_order_acquire)) return;
    if (dialogThread.joinable()) {
        if (threadRunning.load(std::memory_order_acquire)) return;
        dialogThread.join();
    }

    threadRunning.store(true, std::memory_order_release);
    HANDLE readyEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    dialogThread = std::thread(DialogThreadProc, readyEvent);
    if (readyEvent) {
        WaitForSingleObject(readyEvent, 2000);
        CloseHandle(readyEvent);
    }
}

void PostShow(DialogRequest* req) {
    if (shuttingDown.load(std::memory_order_acquire)) {
        delete req;
        return;
    }
    EnsureThread();
    const DWORD tid = dialogThreadId.load(std::memory_order_acquire);
    if (!tid) {
        delete req;
        return;
    }
    if (PostThreadMessageW(tid, WM_APP_DIALOG_SHOW, 0, reinterpret_cast<LPARAM>(req))) {
        dialogVisible.store(true, std::memory_order_release);
    } else {
        delete req;
    }
}

AutoInit _subNotifyShutdown{[] {
    HookEngine::WindowGeometryChanged.subscribe([] {
        if (!dialogVisible.load(std::memory_order_acquire)) return;
        if (const DWORD tid = dialogThreadId.load(std::memory_order_acquire)) {
            PostThreadMessageW(tid, WM_APP_DIALOG_SYNC, 0, 0);
        }
    });
}};

} // namespace

// ==================== Public API ====================

void ShowNotice(
    std::wstring_view title, std::wstring_view message,
    std::wstring_view okText, std::wstring_view warning
) {
    auto* req = new DialogRequest;
    req->props.variant = DialogVariant::Single;
    req->props.title = std::wstring(title);
    req->props.message = std::wstring(message);
    req->props.okText = std::wstring(okText);
    req->props.warning = std::wstring(warning);
    req->props.closeOnBackdrop = false;
    PostShow(req);
}

void ShowConfirm(
    std::wstring_view title, std::wstring_view message, std::wstring_view warning,
    std::function<void()> onConfirm,
    std::wstring_view okText, std::wstring_view cancelText
) {
    auto* req = new DialogRequest;
    req->props.variant = DialogVariant::Confirm;
    req->props.title = std::wstring(title);
    req->props.message = std::wstring(message);
    req->props.warning = std::wstring(warning);
    req->props.okText = std::wstring(okText);
    req->props.cancelText = std::wstring(cancelText);
    req->props.closeOnBackdrop = false;
    req->onConfirm = std::move(onConfirm);
    PostShow(req);
}

void Hide() {
    const DWORD tid = dialogThreadId.load(std::memory_order_acquire);
    if (tid && PostThreadMessageW(tid, WM_APP_DIALOG_HIDE, 0, 0)) {
        dialogVisible = false;
    }
}

bool IsVisible() {
    return dialogVisible;
}

void Shutdown(bool isProcessTerminate) {
    DWORD tid = 0;
    {
        std::scoped_lock stateLock(stateMutex);
        shuttingDown.store(true, std::memory_order_release);
        tid = dialogThreadId.load(std::memory_order_acquire);
    }
    dialogVisible.store(false, std::memory_order_release);
    std::thread threadToFinish;
    {
        std::scoped_lock lock(threadMutex);
        threadToFinish = std::move(dialogThread);
    }
    if (!threadToFinish.joinable()) return;
    if (isProcessTerminate) {
        threadToFinish.detach();
        return;
    }
    if (tid) {
        PostThreadMessageW(tid, WM_QUIT, 0, 0);
    }
    threadToFinish.join();
}

} // namespace NotifyDialog
