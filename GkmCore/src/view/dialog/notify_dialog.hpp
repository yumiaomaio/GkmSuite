#pragma once

#include <functional>
#include <string_view>

namespace NotifyDialog {

void ShowNotice(
    std::wstring_view title, std::wstring_view message,
    std::wstring_view okText = L"OK", std::wstring_view warning = {}
);

// onConfirm runs on the dedicated dialog thread and must be thread-safe.
void ShowConfirm(
    std::wstring_view title, std::wstring_view message, std::wstring_view warning,
    std::function<void()> onConfirm,
    std::wstring_view okText = L"确定", std::wstring_view cancelText = L"取消"
);

void Hide();
bool IsVisible();
void Shutdown(bool isProcessTerminate);

} // namespace NotifyDialog
