/**
 * @file html_dump.cpp
 * @brief URL recording, clipboard copying, and raw HTML content capture for UIToolkit WebViews and Documents.
 *
 * Key Mechanisms:
 * - Passive URL Interception: Hooks UIToolkitWebView.Set and UIToolkitDocument.PreloadAsync
 *   to append requested URLs to _GkmSuite/html_urls.txt or copy to system clipboard.
 * - Raw Document Extraction: Hooks UIToolkitDocument.ParseAsync to write unmodified HTML
 *   payloads as UTF-8 files into _GkmSuite/html/.
 * - Config-Gated Pass-Through: Purely observer hooks that never mutate or replace payloads;
 *   controlled independently by html_dump_url, html_dump_content, and html_copy
 *   (0 = off, 1 = copy only, 2 = copy + silent system notification, 3 = copy + sound notification).
 */

#include "core/hook_registry.hpp"
#include "core/config/main.hpp"
#include "core/util/log.hpp"
#include "core/util/platform.hpp"
#include "il2cpp/types.hpp"

#include <windows.h>
#include <shellapi.h>
#include <algorithm>
#include <cwchar>
#include <filesystem>
#include <format>
#include <iterator>
#include <mutex>
#include <string>
#include <string_view>

namespace {

namespace fs = std::filesystem;

// ==================== Constants & Types ====================

constexpr bool kLog = true;

// ==================== IL2CPP Metadata Reflection ====================

il2cpp::AutoClass _clsUIToolkitWebView{"UIToolkitWebView", "Campus.Common", "Assembly-CSharp"};
il2cpp::AutoClass _clsUIToolkitDoc{"UIToolkitDocument", "Campus.Common", "Assembly-CSharp"};

// ==================== Internal State ====================

std::mutex ioMutex;
std::wstring lastUrl;
std::wstring lastCopiedUrl;
uint32_t htmlIndex = 1;

// ==================== Hook Declarations & Orig ====================

void UIToolkitWebView_Set_Hook(void* self, void* url, const MethodInfo* method);
decltype(&UIToolkitWebView_Set_Hook) UIToolkitWebView_Set_Orig = nullptr;

void* UIToolkitDocument_PreloadAsync_Hook(void* retBuf, void* url, void* cancelToken, const MethodInfo* method);
decltype(&UIToolkitDocument_PreloadAsync_Hook) UIToolkitDocument_PreloadAsync_Orig = nullptr;

void* UIToolkitDocument_ParseAsync_Hook(void* retBuf, void* html, void* cancelToken, const MethodInfo* method);
decltype(&UIToolkitDocument_ParseAsync_Hook) UIToolkitDocument_ParseAsync_Orig = nullptr;

// ==================== Auto Registration ====================

AutoHookMethod _regUIToolkitWebViewSet{
    &_clsUIToolkitWebView, "Set", {"System.String"}, UIToolkitWebView_Set_Hook, &UIToolkitWebView_Set_Orig
};

AutoHookMethod _regUIToolkitDocPreloadAsync{
    &_clsUIToolkitDoc,
    "PreloadAsync",
    {"System.String", "System.Threading.CancellationToken"},
    UIToolkitDocument_PreloadAsync_Hook,
    &UIToolkitDocument_PreloadAsync_Orig
};

AutoHookMethod _regUIToolkitDocParseAsync{
    &_clsUIToolkitDoc,
    "ParseAsync",
    {"System.String", "System.Threading.CancellationToken"},
    UIToolkitDocument_ParseAsync_Hook,
    &UIToolkitDocument_ParseAsync_Orig
};

// ==================== Implementation & Slices ====================

// -------------------- Notification & Clipboard Helpers --------------------

void ShowSystemNotification(std::wstring_view title, std::wstring_view message, bool playSound) {
    NOTIFYICONDATAW nid{
        .cbSize = sizeof(nid),
        .hWnd = GetHWnd(),
        .uID = 0x48544D4C, // 'HTML'
        .uFlags = NIF_INFO,
        .dwInfoFlags = NIIF_INFO | (playSound ? 0u : NIIF_NOSOUND),
    };

    const auto copyBounded = [](auto& dst, std::wstring_view src) {
        const size_t n = std::min(src.size(), std::size(dst) - 1);
        if (n > 0) std::wmemcpy(dst, src.data(), n);
    };
    copyBounded(nid.szInfoTitle, title);
    copyBounded(nid.szInfo, message);

    if (!Shell_NotifyIconW(NIM_MODIFY, &nid)) {
        Shell_NotifyIconW(NIM_ADD, &nid);
    }
}

bool CopyUrlToClipboard(std::wstring_view url) {
    if (url.empty()) return false;

    const size_t byteCount = (url.size() + 1) * sizeof(wchar_t);
    HGLOBAL memHandle = GlobalAlloc(GMEM_MOVEABLE, byteCount);
    if (!memHandle) return false;

    auto* locked = static_cast<wchar_t*>(GlobalLock(memHandle));
    if (!locked) {
        GlobalFree(memHandle);
        return false;
    }
    std::wmemcpy(locked, url.data(), url.size());
    locked[url.size()] = L'\0';
    GlobalUnlock(memHandle);

    HWND hwnd = GetHWnd();
    bool opened = false;
    for (int i = 0; i < 5; ++i) {
        if (OpenClipboard(hwnd)) {
            opened = true;
            break;
        }
        Sleep(10);
    }
    if (!opened) {
        GlobalFree(memHandle);
        return false;
    }

    EmptyClipboard();
    const bool success = (SetClipboardData(CF_UNICODETEXT, memHandle) != nullptr);
    if (!success) {
        GlobalFree(memHandle);
    }
    CloseClipboard();

    if (success) {
        log_write<kLog>(L"[html_dump] URL copied to clipboard: {}\n", url);
    }
    return success;
}

void RecordUrl(std::wstring_view url) {
    if (url.empty()) return;

    {
        std::scoped_lock lock(ioMutex);
        lastUrl = std::wstring(url);
    }

    using enum Config::Enums::HtmlCopy;
    if (const Config::Enums::HtmlCopy copyMode = Config::HtmlCopy; copyMode != Disabled) {
        std::scoped_lock lock(ioMutex);
        if (lastCopiedUrl != url && CopyUrlToClipboard(url)) {
            lastCopiedUrl = std::wstring(url);
            switch (copyMode) {
            case Disabled:
            case CopyOnly:
                break;
            case CopyAndSilentToast:
                ShowSystemNotification(L"URL 已复制到剪贴板", url, false);
                break;
            case CopyAndAudibleToast:
                ShowSystemNotification(L"URL 已复制到剪贴板", url, true);
                break;
            }
        }
    }

    if (!Config::HtmlDumpUrl) return;

    std::scoped_lock lock(ioMutex);

    const auto baseDir = fs::path(DllDir()) / CONFIG_DIR;
    std::error_code ec;
    fs::create_directories(baseDir, ec);

    const auto filePath = baseDir / L"html_urls.txt";
    HANDLE fileHandle = CreateFileW(
        filePath.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
        FILE_ATTRIBUTE_NORMAL, nullptr
    );
    if (fileHandle == INVALID_HANDLE_VALUE) return;

    SYSTEMTIME st{};
    GetLocalTime(&st);
    const std::string line = std::format(
        "[{:04}-{:02}-{:02} {:02}:{:02}:{:02}] {}\r\n", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
        wstr_to_utf8(url)
    );
    DWORD written = 0;
    WriteFile(fileHandle, line.data(), static_cast<DWORD>(line.size()), &written, nullptr);
    CloseHandle(fileHandle);

    log_write<kLog>(L"[html_dump] URL recorded: {}\n", url);
}

void DumpHtml(std::wstring_view html) {
    if (html.empty() || !Config::HtmlDumpContent) return;

    std::scoped_lock lock(ioMutex);

    const auto baseDir = fs::path(DllDir()) / CONFIG_DIR / L"html";
    std::error_code ec;
    fs::create_directories(baseDir, ec);

    SYSTEMTIME st{};
    GetLocalTime(&st);
    const uint32_t idx = htmlIndex++;
    const std::wstring filename = std::format(
        L"doc_{:04}_{:04}{:02}{:02}_{:02}{:02}{:02}.html", idx, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute,
        st.wSecond
    );

    const auto filePath = baseDir / filename;
    HANDLE fileHandle = CreateFileW(
        filePath.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr
    );
    if (fileHandle == INVALID_HANDLE_VALUE) return;

    DWORD written = 0;
    if (!lastUrl.empty()) {
        const std::string header = std::format(
            "<!-- Source URL: {} -->\n<!-- Dump Time: {:04}-{:02}-{:02} {:02}:{:02}:{:02} -->\n", wstr_to_utf8(lastUrl),
            st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond
        );
        WriteFile(fileHandle, header.data(), static_cast<DWORD>(header.size()), &written, nullptr);
    }

    const std::string utf8Html = wstr_to_utf8(html);
    WriteFile(fileHandle, utf8Html.data(), static_cast<DWORD>(utf8Html.size()), &written, nullptr);
    CloseHandle(fileHandle);

    log_write<kLog>(L"[html_dump] HTML captured ({} chars) -> {}\n", html.size(), filename);
}

// -------------------- UIToolkit Hooks --------------------

// Campus.Common.UIToolkitWebView.Set
void UIToolkitWebView_Set_Hook(void* self, void* url, const MethodInfo* method) {
    RecordUrl(il2cpp::ManagedStringView(url));
    UIToolkitWebView_Set_Orig(self, url, method);
}

// Campus.Common.UIToolkitDocument.PreloadAsync
void* UIToolkitDocument_PreloadAsync_Hook(void* retBuf, void* url, void* cancelToken, const MethodInfo* method) {
    RecordUrl(il2cpp::ManagedStringView(url));
    return UIToolkitDocument_PreloadAsync_Orig(retBuf, url, cancelToken, method);
}

// Campus.Common.UIToolkitDocument.ParseAsync
void* UIToolkitDocument_ParseAsync_Hook(void* retBuf, void* html, void* cancelToken, const MethodInfo* method) {
    DumpHtml(il2cpp::ManagedStringView(html));
    return UIToolkitDocument_ParseAsync_Orig(retBuf, html, cancelToken, method);
}

} // namespace
