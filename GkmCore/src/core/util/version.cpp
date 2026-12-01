/**
 * @file version.cpp
 * @brief Build version metadata and lightweight GitHub Releases update check.
 *
 * Key Mechanisms:
 * - Non-Blocking WinHTTP Fetch: Queries GitHub Releases latest endpoint once after the
 *   game window attaches, using system proxy settings and tight timeouts.
 * - Date-Version Comparison: Normalizes YYYY.MM.DD / YYYYMMDD / v-prefixed tags into
 *   comparable numeric tuples so minor hotfix suffixes (e.g. .1) compare accurately.
 * - Silent Failure & Shutdown Guard: Network errors or rate limits only log and never
 *   interrupt gameplay; dialog dispatch aborts cleanly if shutdown has started.
 */

#include "core/util/version.hpp"
#include "core/config/main.hpp"
#include "core/hook_engine.hpp"
#include "core/hook_registry.hpp"
#include "core/util/lang.hpp"
#include "core/util/log.hpp"
#include "core/util/platform.hpp"
#include "view/dialog/notify_dialog.hpp"

#include <nlohmann/json.hpp>
#include <shellapi.h>
#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace Version {
namespace {

constexpr bool kLog = true;
constexpr wchar_t kApiHost[] = L"api.github.com";
constexpr wchar_t kReleasePath[] = L"/repos/yumiaomaio/GkmSuite/releases/latest";
constexpr wchar_t kDefaultReleaseUrl[] = L"https://github.com/yumiaomaio/GkmSuite/releases/latest";
constexpr std::string_view kAllowedReleasePrefix = "https://github.com/yumiaomaio/GkmSuite/";
constexpr DWORD kConnectTimeoutMs = 3000;
constexpr DWORD kTransferTimeoutMs = 5000;
constexpr size_t kMaxResponseBytes = 256 * 1024;

std::atomic<bool> checkStarted{false};
std::atomic<bool> shuttingDown{false};

struct WinHttpHandle {
    HINTERNET handle = nullptr;
    ~WinHttpHandle() {
        if (handle) WinHttpCloseHandle(handle);
    }
    WinHttpHandle() = default;
    explicit WinHttpHandle(HINTERNET h) : handle(h) {}
    WinHttpHandle(const WinHttpHandle&) = delete;
    WinHttpHandle& operator=(const WinHttpHandle&) = delete;
    explicit operator bool() const { return handle != nullptr; }
};

std::string_view TrimAscii(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) {
        s.remove_prefix(1);
    }
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) {
        s.remove_suffix(1);
    }
    return s;
}

std::vector<uint32_t> ParseDateVersion(std::string_view tag) {
    tag = TrimAscii(tag);
    if (!tag.empty() && (tag.front() == 'v' || tag.front() == 'V')) {
        tag.remove_prefix(1);
    }

    std::vector<uint32_t> parts;
    size_t i = 0;
    while (i < tag.size() && std::isdigit(static_cast<unsigned char>(tag[i]))) {
        uint64_t val = 0;
        const size_t start = i;
        while (i < tag.size() && std::isdigit(static_cast<unsigned char>(tag[i]))) {
            val = val * 10 + static_cast<uint64_t>(tag[i] - '0');
            if (val > 99999999ULL) val = 99999999ULL;
            ++i;
        }
        const size_t digits = i - start;

        // Expand compact YYYYMMDD into {YYYY, MM, DD}.
        if (parts.empty() && digits == 8 && val >= 19000101ULL) {
            parts.push_back(static_cast<uint32_t>(val / 10000ULL));
            parts.push_back(static_cast<uint32_t>((val / 100ULL) % 100ULL));
            parts.push_back(static_cast<uint32_t>(val % 100ULL));
        } else {
            parts.push_back(static_cast<uint32_t>(val));
        }

        if (i < tag.size() && (tag[i] == '.' || tag[i] == '-' || tag[i] == '_') &&
            i + 1 < tag.size() && std::isdigit(static_cast<unsigned char>(tag[i + 1]))) {
            ++i;
            continue;
        }
        break;
    }
    return parts;
}

bool IsRemoteNewer(std::string_view remoteTag, std::string_view localTag) {
    const auto remoteParts = ParseDateVersion(remoteTag);
    const auto localParts = ParseDateVersion(localTag);
    if (remoteParts.empty() || localParts.empty()) return false;

    const size_t count = std::max(remoteParts.size(), localParts.size());
    for (size_t i = 0; i < count; ++i) {
        const uint32_t r = (i < remoteParts.size()) ? remoteParts[i] : 0;
        const uint32_t l = (i < localParts.size()) ? localParts[i] : 0;
        if (r != l) return r > l;
    }
    return false;
}

std::optional<std::string> FetchLatestReleaseJson() {
    const std::wstring userAgent = std::format(L"GkmSuite/{}", kVersionWide);
    WinHttpHandle session{
        WinHttpOpen(userAgent.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
            WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0)
    };
    if (!session) {
        session.handle = WinHttpOpen(
            userAgent.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
            WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0
        );
    }
    if (!session) {
        log_write<kLog>(L"[update] WinHttpOpen failed: {}\n", GetLastError());
        return std::nullopt;
    }

    WinHttpSetTimeouts(
        session.handle, kConnectTimeoutMs, kConnectTimeoutMs,
        kTransferTimeoutMs, kTransferTimeoutMs
    );

    WinHttpHandle connect{WinHttpConnect(session.handle, kApiHost,
        INTERNET_DEFAULT_HTTPS_PORT, 0)};
    if (!connect) {
        log_write<kLog>(L"[update] WinHttpConnect failed: {}\n", GetLastError());
        return std::nullopt;
    }

    WinHttpHandle request{WinHttpOpenRequest(
        connect.handle, L"GET", kReleasePath, nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
        WINHTTP_FLAG_SECURE
    )};
    if (!request) {
        log_write<kLog>(L"[update] WinHttpOpenRequest failed: {}\n", GetLastError());
        return std::nullopt;
    }

    constexpr wchar_t kHeaders[] = L"Accept: application/vnd.github+json\r\n";
    if (!WinHttpSendRequest(request.handle, kHeaders, static_cast<DWORD>(-1),
        WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.handle, nullptr)) {
        log_write<kLog>(L"[update] Request failed: {}\n", GetLastError());
        return std::nullopt;
    }

    DWORD statusCode = 0;
    DWORD statusSize = sizeof(statusCode);
    if (!WinHttpQueryHeaders(
            request.handle, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX,&statusCode, &statusSize,
            WINHTTP_NO_HEADER_INDEX
        )) {
        log_write<kLog>(L"[update] WinHttpQueryHeaders failed: {}\n", GetLastError());
        return std::nullopt;
    }
    if (statusCode != 200) {
        log_write<kLog>(L"[update] GitHub API returned HTTP {}\n", statusCode);
        return std::nullopt;
    }

    std::string body;
    DWORD available = 0;
    while (WinHttpQueryDataAvailable(request.handle, &available) && available > 0) {
        if (body.size() + available > kMaxResponseBytes) {
            log_write<kLog>(L"[update] Response exceeded size cap\n");
            return std::nullopt;
        }
        const size_t offset = body.size();
        body.resize(offset + available);
        DWORD readBytes = 0;
        if (!WinHttpReadData(request.handle, body.data() + offset, available, &readBytes)) {
            log_write<kLog>(L"[update] WinHttpReadData failed: {}\n", GetLastError());
            return std::nullopt;
        }
        body.resize(offset + readBytes);
    }

    return body;
}

void RunUpdateCheckWorker() {
    const auto body = FetchLatestReleaseJson();
    if (!body || shuttingDown.load(std::memory_order_acquire)) return;

    const auto doc = nlohmann::json::parse(*body, nullptr, false);
    if (doc.is_discarded() || !doc.is_object()) {
        log_write<kLog>(L"[update] Invalid JSON payload\n");
        return;
    }
    if (doc.value("draft", false) || doc.value("prerelease", false)) {
        return;
    }

    const std::string remoteTag = doc.value("tag_name", std::string{});
    if (remoteTag.empty()) return;

    if (!IsRemoteNewer(remoteTag, kVersionUtf8)) {
        log_write<kLog>(L"[update] Up to date (local={}, latest={})\n", kVersionWide, utf8_to_wstr(remoteTag));
        return;
    }

    const std::string htmlUrl = doc.value("html_url", std::string{});
    const std::wstring releaseUrl = htmlUrl.starts_with(kAllowedReleasePrefix)
        ? utf8_to_wstr(htmlUrl)
        : std::wstring(kDefaultReleaseUrl);
    const std::wstring remoteTagW = utf8_to_wstr(remoteTag);
    log_write<kLog>(L"[update] New version available: {} (current {})\n", remoteTagW, kVersionWide);

    while (!shuttingDown.load(std::memory_order_acquire)) {
        HWND hwnd = GetHWnd();
        RECT rc{};
        if (hwnd && IsWindow(hwnd) && IsWindowVisible(hwnd) && !IsIconic(hwnd) &&
            GetClientRect(hwnd, &rc) && rc.right > rc.left && rc.bottom > rc.top) {
            break;
        }
        Sleep(100);
    }
    if (shuttingDown.load(std::memory_order_acquire) || NotifyDialog::IsVisible()) return;

    const bool zh = Lang::IsChinese();
    const std::wstring title = zh ? L"发现新版本" : L"Update available";
    const std::wstring msg = zh
        ? std::format(L"检测到新版本 {}（当前版本 {}），是否前往 GitHub 下载？", remoteTagW, kVersionWide)
        : std::format(L"A new version {} is available (current {}). Open GitHub Releases?", remoteTagW, kVersionWide);
    const std::wstring okText = zh ? L"前往下载" : L"Download";
    const std::wstring cancelText = zh ? L"暂不" : L"Later";

    NotifyDialog::ShowConfirm(
        title, msg, {},
        [releaseUrl] {
            ShellExecuteW(
                nullptr, L"open", releaseUrl.c_str(),
                nullptr, nullptr, SW_SHOWNORMAL
            );
        },
        okText, cancelText
    );
}

const bool regWindowAttached = [] {
    HookEngine::AddWindowAttachedSink(ScheduleUpdateCheck);
    return true;
}();

AutoInit _subShutdown{[] {
    HookEngine::ShutdownRequested.subscribe([](bool) { shuttingDown.store(true, std::memory_order_release); });
}};

} // namespace

void ScheduleUpdateCheck() {
    if (!Config::enabled || !Config::checkUpdateOnStartup) return;
    if (shuttingDown.load(std::memory_order_acquire)) return;
    if (checkStarted.exchange(true, std::memory_order_acq_rel)) return;

    log_write<kLog>(L"[update] Checking GitHub releases (current={})\n", kVersionWide);
    std::thread(RunUpdateCheckWorker).detach();
}

} // namespace Version
