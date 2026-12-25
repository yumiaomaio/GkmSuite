#pragma once

#include <functional>
#include <string_view>

namespace NotifyDialog {

// Requests are queued FIFO so concurrent notices/confirmations are shown sequentially.
// onUserClose fires only when the user actually closes/confirms the dialog (not on shutdown/hide/failure).
void ShowNotice(
    std::wstring_view title, std::wstring_view message,
    std::wstring_view okText = L"OK", std::wstring_view warning = {},
    std::function<void()> onUserClose = {}
);

// onConfirm and onDismiss run on the dedicated dialog thread (or caller thread if scheduling
// fails) and must be thread-safe. Exactly one of onConfirm or onDismiss is invoked per call
// across confirm, cancel, close, hide, and non-terminate shutdown.
// onUserClose fires only on user-initiated confirm/cancel/close (not on shutdown/hide/failure).
void ShowConfirm(
    std::wstring_view title, std::wstring_view message, std::wstring_view warning,
    std::function<void()> onConfirm,
    std::wstring_view okText = L"确定", std::wstring_view cancelText = L"取消",
    std::function<void()> onDismiss = {},
    std::function<void()> onUserClose = {}
);

void Hide();
bool IsVisible();
void Shutdown(bool isProcessTerminate);

} // namespace NotifyDialog
