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

// ==================== Internal State ====================

std::mutex threadMutex;
std::thread dialogThread;
std::atomic<DWORD> dialogThreadId{0};
std::atomic<bool> dialogVisible{false};
std::atomic<bool> shuttingDown{false};

// ==================== Implementation & Slices ====================

void DialogThreadProc(HANDLE readyEvent) {
    HWND host = GetHWnd();
    if (!host || !IsWindow(host)) {
        log_write<true>(L"[notify] dialog thread: no host window, exiting\n");
        if (readyEvent) SetEvent(readyEvent);
        return;
    }

    PromptDialog dialog(host);
    // Force Win32 message queue creation before signaling readiness to PostThreadMessageW callers.
    MSG msg{};
    PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
    dialogThreadId.store(GetCurrentThreadId(), std::memory_order_release);
    if (readyEvent) SetEvent(readyEvent);
    log_write<true>(L"[notify] dialog thread ready\n");

    while (GetMessageW(&msg, nullptr, 0, 0)) {
        if (msg.message == WM_APP_DIALOG_SHOW) {
            auto* req = reinterpret_cast<DialogRequest*>(msg.lParam);
            dialog.events = {};
            dialog.events.onConfirm = [&dialog, cb = std::move(req->onConfirm)] {
                dialogVisible = false;
                if (cb) cb();
                dialog.Hide();
            };
            dialog.events.onCancel = [&dialog] {
                dialogVisible = false;
                dialog.Hide();
            };
            dialog.events.onClose = [&dialog] {
                dialogVisible = false;
                dialog.Hide();
            };
            dialog.Show(req->props);
            delete req;
        } else if (msg.message == WM_APP_DIALOG_HIDE) {
            dialogVisible = false;
            dialog.Hide();
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    dialogThreadId.store(0, std::memory_order_release);
}

void EnsureThread() {
    std::scoped_lock lock(threadMutex);
    if (shuttingDown.load(std::memory_order_acquire) || dialogThread.joinable()) return;

    HANDLE readyEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    dialogThread = std::thread(DialogThreadProc, readyEvent);
    if (readyEvent) {
        WaitForSingleObject(readyEvent, 2000);
        CloseHandle(readyEvent);
    }
}

void PostShow(DialogRequest* req) {
    EnsureThread();
    const DWORD tid = dialogThreadId.load(std::memory_order_acquire);
    if (!tid) {
        delete req;
        return;
    }
    if (PostThreadMessageW(tid, WM_APP_DIALOG_SHOW, 0, reinterpret_cast<LPARAM>(req))) {
        dialogVisible = true;
    } else {
        delete req;
    }
}

AutoInit _subNotifyShutdown{[] {
    HookEngine::ShutdownRequested.subscribe([](bool isProcessTerminate) {
        shuttingDown.store(true, std::memory_order_release);
        std::thread threadToFinish;
        DWORD tid = 0;
        {
            std::scoped_lock lock(threadMutex);
            tid = dialogThreadId.load(std::memory_order_acquire);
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

} // namespace NotifyDialog
