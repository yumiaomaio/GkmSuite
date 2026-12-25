/**
 * @file notify_dialog.cpp
 * @brief Non-blocking FIFO dialog facade running PromptDialog on a dedicated UI thread.
 *
 * Key Mechanisms:
 * - Dedicated Thread Message Loop: Owns PromptDialog and its DComp window off the game thread
 *   so animations and input remain responsive even while the game thread is busy.
 * - FIFO Presentation Queue: Queues concurrent notices and confirmations so callers never
 *   overwrite an active dialog; advances via WM_APP_DIALOG_NEXT after each user dismissal.
 */

#include "notify_dialog.hpp"
#include "prompt_dialog.hpp"

#include "core/hook_engine.hpp"
#include "core/hook_registry.hpp"
#include "core/util/log.hpp"
#include "core/util/platform.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

namespace NotifyDialog {
namespace {

// ==================== Constants & Types ====================

struct DialogSettlement {
    std::function<void()> onConfirm;
    std::function<void()> onDismiss;
    std::function<void()> onUserClose;
    std::atomic<bool> settled{false};

    void ConfirmByUser() {
        if (settled.exchange(true, std::memory_order_acq_rel)) return;
        auto ack = std::move(onUserClose);
        auto cb = std::move(onConfirm);
        onDismiss = nullptr;
        if (ack) ack();
        if (cb) cb();
    }

    void DismissByUser() {
        if (settled.exchange(true, std::memory_order_acq_rel)) return;
        auto ack = std::move(onUserClose);
        auto cb = std::move(onDismiss);
        onConfirm = nullptr;
        if (ack) ack();
        if (cb) cb();
    }

    void CancelSystem() {
        if (settled.exchange(true, std::memory_order_acq_rel)) return;
        onUserClose = nullptr;
        onConfirm = nullptr;
        auto cb = std::move(onDismiss);
        if (cb) cb();
    }

    ~DialogSettlement() {
        CancelSystem();
    }
};

struct DialogRequest {
    PromptDialogProps props;
    std::shared_ptr<DialogSettlement> settlement;
};

struct ReadySignal {
    std::mutex mutex;
    std::condition_variable cv;
    bool ready = false;

    void Notify() {
        {
            std::scoped_lock lock(mutex);
            ready = true;
        }
        cv.notify_all();
    }

    void WaitFor(std::chrono::milliseconds timeout) {
        std::unique_lock lock(mutex);
        cv.wait_for(lock, timeout, [this] { return ready; });
    }
};

constexpr UINT WM_APP_DIALOG_SHOW = WM_APP + 3;
constexpr UINT WM_APP_DIALOG_HIDE = WM_APP + 4;
constexpr UINT WM_APP_DIALOG_SYNC = WM_APP + 5;
constexpr UINT WM_APP_DIALOG_NEXT = WM_APP + 6;

// ==================== Internal State ====================

std::mutex threadMutex;
std::mutex stateMutex;
std::thread dialogThread;
std::atomic<DWORD> dialogThreadId{0};
std::atomic<bool> threadRunning{false};
std::atomic<bool> dialogVisible{false};
std::atomic<bool> shuttingDown{false};

// ==================== Implementation & Slices ====================

void DialogThreadProc(std::shared_ptr<ReadySignal> readySignal) {
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    HWND host = GetHWnd();
    if (!host || !IsWindow(host)) {
        log_write<true>(L"[notify] dialog thread: no host window, exiting\n");
        threadRunning.store(false, std::memory_order_release);
        if (readySignal) readySignal->Notify();
        return;
    }

    PromptDialog dialog(host);
    if (!dialog.IsValid()) {
        log_write<true>(L"[notify] dialog thread: failed to initialize overlay, exiting\n");
        threadRunning.store(false, std::memory_order_release);
        if (readySignal) readySignal->Notify();
        return;
    }

    // Force Win32 message queue creation before signaling readiness to PostThreadMessageW callers.
    MSG msg{};
    PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
    const DWORD selfTid = GetCurrentThreadId();
    bool shouldExit = false;
    {
        std::scoped_lock stateLock(stateMutex);
        if (shuttingDown.load(std::memory_order_acquire)) {
            shouldExit = true;
        } else {
            dialogThreadId.store(selfTid, std::memory_order_release);
        }
    }
    if (readySignal) readySignal->Notify();
    if (shouldExit) {
        threadRunning.store(false, std::memory_order_release);
        return;
    }
    log_write<true>(L"[notify] dialog thread ready\n");

    std::deque<std::unique_ptr<DialogRequest>> pendingQueue;
    std::shared_ptr<DialogSettlement> activeSettlement;
    bool hasActiveDialog = false;

    auto showNext = [&] {
        if (hasActiveDialog) return;
        while (!pendingQueue.empty()) {
            auto req = std::move(pendingQueue.front());
            pendingQueue.pop_front();
            if (!req) continue;

            activeSettlement = std::move(req->settlement);
            auto settlement = activeSettlement;
            hasActiveDialog = true;
            dialog.events = {};

            auto finishCurrent = [&dialog, &pendingQueue, &activeSettlement, &hasActiveDialog, selfTid,
                                  settlement](bool confirmed) {
                if (activeSettlement == settlement) {
                    activeSettlement.reset();
                }
                hasActiveDialog = false;
                const bool hasMore = !pendingQueue.empty();
                dialogVisible.store(hasMore, std::memory_order_release);
                dialog.Hide();
                if (settlement) {
                    if (confirmed) settlement->ConfirmByUser();
                    else settlement->DismissByUser();
                }
                // Advance via posted message so dialog.events is never replaced while executing its callback.
                if (hasMore) {
                    PostThreadMessageW(selfTid, WM_APP_DIALOG_NEXT, 0, 0);
                }
            };

            dialog.events.onConfirm = [finishCurrent] { finishCurrent(true); };
            dialog.events.onCancel = [finishCurrent] { finishCurrent(false); };
            dialog.events.onClose = [finishCurrent] { finishCurrent(false); };

            dialog.Show(req->props);
            if (!dialog.IsVisible()) {
                hasActiveDialog = false;
                if (activeSettlement == settlement) activeSettlement.reset();
                if (settlement) settlement->CancelSystem();
                continue;
            }
            dialogVisible.store(true, std::memory_order_release);
            return;
        }
        dialogVisible.store(false, std::memory_order_release);
    };

    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.message == WM_APP_DIALOG_SHOW) {
            std::unique_ptr<DialogRequest> req(reinterpret_cast<DialogRequest*>(msg.lParam));
            if (req) {
                pendingQueue.push_back(std::move(req));
                dialogVisible.store(true, std::memory_order_release);
                showNext();
            }
        } else if (msg.message == WM_APP_DIALOG_NEXT) {
            showNext();
        } else if (msg.message == WM_APP_DIALOG_HIDE) {
            hasActiveDialog = false;
            dialogVisible.store(false, std::memory_order_release);
            if (activeSettlement) {
                auto prev = std::move(activeSettlement);
                prev->CancelSystem();
            }
            while (!pendingQueue.empty()) {
                auto queued = std::move(pendingQueue.front());
                pendingQueue.pop_front();
                if (queued && queued->settlement) queued->settlement->CancelSystem();
            }
            dialog.Hide();
        } else if (msg.message == WM_APP_DIALOG_SYNC) {
            dialog.SyncAnchor();
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    // Zero dialogThreadId under stateMutex before draining leftover messages so no concurrent
    // PostShow can enqueue after the drain finishes.
    {
        std::scoped_lock stateLock(stateMutex);
        dialogThreadId.store(0, std::memory_order_release);
    }

    hasActiveDialog = false;
    dialogVisible.store(false, std::memory_order_release);
    if (activeSettlement) {
        auto prev = std::move(activeSettlement);
        prev->CancelSystem();
    }
    while (!pendingQueue.empty()) {
        auto queued = std::move(pendingQueue.front());
        pendingQueue.pop_front();
        if (queued && queued->settlement) queued->settlement->CancelSystem();
    }

    MSG leftover{};
    while (PeekMessageW(&leftover, nullptr, WM_APP_DIALOG_SHOW, WM_APP_DIALOG_SHOW, PM_REMOVE)) {
        auto* req = reinterpret_cast<DialogRequest*>(leftover.lParam);
        if (req && req->settlement) req->settlement->CancelSystem();
        delete req;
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
    auto readySignal = std::make_shared<ReadySignal>();
    dialogThread = std::thread(DialogThreadProc, readySignal);
    readySignal->WaitFor(std::chrono::milliseconds(2000));
}

void PostShow(DialogRequest* req) {
    if (shuttingDown.load(std::memory_order_acquire)) {
        if (req->settlement) req->settlement->CancelSystem();
        delete req;
        return;
    }
    EnsureThread();
    bool posted = false;
    {
        std::scoped_lock stateLock(stateMutex);
        const DWORD tid = dialogThreadId.load(std::memory_order_acquire);
        if (!shuttingDown.load(std::memory_order_acquire) && tid != 0) {
            posted = PostThreadMessageW(tid, WM_APP_DIALOG_SHOW, 0, reinterpret_cast<LPARAM>(req)) != FALSE;
            if (posted) {
                dialogVisible.store(true, std::memory_order_release);
            }
        }
    }
    if (!posted) {
        if (req->settlement) req->settlement->CancelSystem();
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
    std::wstring_view okText, std::wstring_view warning,
    std::function<void()> onUserClose
) {
    auto* req = new DialogRequest;
    req->props.variant = DialogVariant::Single;
    req->props.title = std::wstring(title);
    req->props.message = std::wstring(message);
    req->props.okText = std::wstring(okText);
    req->props.warning = std::wstring(warning);
    req->props.closeOnBackdrop = false;
    if (onUserClose) {
        req->settlement = std::make_shared<DialogSettlement>();
        req->settlement->onUserClose = std::move(onUserClose);
    }
    PostShow(req);
}

void ShowConfirm(
    std::wstring_view title, std::wstring_view message, std::wstring_view warning,
    std::function<void()> onConfirm,
    std::wstring_view okText, std::wstring_view cancelText,
    std::function<void()> onDismiss,
    std::function<void()> onUserClose
) {
    auto* req = new DialogRequest;
    req->props.variant = DialogVariant::Confirm;
    req->props.title = std::wstring(title);
    req->props.message = std::wstring(message);
    req->props.warning = std::wstring(warning);
    req->props.okText = std::wstring(okText);
    req->props.cancelText = std::wstring(cancelText);
    req->props.closeOnBackdrop = false;
    if (onConfirm || onDismiss || onUserClose) {
        req->settlement = std::make_shared<DialogSettlement>();
        req->settlement->onConfirm = std::move(onConfirm);
        req->settlement->onDismiss = std::move(onDismiss);
        req->settlement->onUserClose = std::move(onUserClose);
    }
    PostShow(req);
}

void Hide() {
    const DWORD tid = dialogThreadId.load(std::memory_order_acquire);
    if (tid && PostThreadMessageW(tid, WM_APP_DIALOG_HIDE, 0, 0)) {
        dialogVisible.store(false, std::memory_order_release);
    }
}

bool IsVisible() {
    return dialogVisible.load(std::memory_order_acquire);
}

void Shutdown(bool isProcessTerminate) {
    shuttingDown.store(true, std::memory_order_release);
    if (isProcessTerminate) return;

    DWORD tid = 0;
    {
        std::scoped_lock stateLock(stateMutex);
        tid = dialogThreadId.load(std::memory_order_acquire);
    }
    dialogVisible.store(false, std::memory_order_release);
    std::thread threadToFinish;
    {
        std::scoped_lock lock(threadMutex);
        threadToFinish = std::move(dialogThread);
    }
    if (!threadToFinish.joinable()) return;
    if (tid) {
        PostThreadMessageW(tid, WM_QUIT, 0, 0);
    }
    threadToFinish.join();
}

} // namespace NotifyDialog
