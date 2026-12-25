/**
 * @file version.cpp
 * @brief Build version metadata, GitHub Releases update check, and remote notice delivery.
 *
 * Key Mechanisms:
 * - Dual-Track Fetch (No API Quota): Checks remote notice.json from raw.githubusercontent.com
 *   first (for breaking-change/maintenance alerts), then queries github.com /releases/latest
 *   via a 0-byte HEAD redirect to detect new releases without hitting GitHub API rate limits.
 * - Proxy Fallback & Cancellation: Retries without proxy on auto-proxy failures, closes
 *   in-flight WinHTTP handles on shutdown, and joins cleanly when not terminating.
 * - Date-Version Comparison: Normalizes YYYY.MM.DD / YYYYMMDD / v-prefixed tags into
 *   comparable numeric tuples for both update checks and notice version-range filters.
 */

#include "core/util/version.hpp"
#include "core/config/main.hpp"
#include "core/hook_engine.hpp"
#include "core/util/data_dir.hpp"
#include "core/util/lang.hpp"
#include "core/util/log.hpp"
#include "core/util/platform.hpp"
#include "core/util/winhttp_handle.hpp"
#include "view/dialog/notify_dialog.hpp"

#include <nlohmann/json.hpp>
#include <shellapi.h>
#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cwctype>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace Version {
namespace {

constexpr bool kLog = true;

constexpr wchar_t kGithubHost[] = L"github.com";
constexpr wchar_t kLatestReleasePath[] = L"/yumiaomaio/GkmSuite/releases/latest";
constexpr std::wstring_view kTagUrlPrefix = L"https://github.com/yumiaomaio/GkmSuite/releases/tag/";
constexpr std::wstring_view kTagPathPrefix = L"/yumiaomaio/GkmSuite/releases/tag/";

constexpr wchar_t kRawHost[] = L"raw.githubusercontent.com";
constexpr wchar_t kNoticePath[] = L"/yumiaomaio/GkmSuite/main/notice.json";
constexpr std::string_view kAllowedUrlPrefix = "https://github.com/yumiaomaio/GkmSuite/";
constexpr wchar_t kDismissedNoticeFile[] = L"dismissed_notice.txt";

constexpr DWORD kConnectTimeoutMs = 3000;
constexpr DWORD kTransferTimeoutMs = 5000;
constexpr DWORD kMaxLocationBytes = 4096;
constexpr size_t kMaxNoticeBytes = 16 * 1024;
constexpr size_t kMaxTagLength = 64;
constexpr size_t kMaxNoticeIdLength = 64;
constexpr size_t kMaxUrlLength = 512;
constexpr auto kWindowWaitPollInterval = std::chrono::milliseconds(250);
constexpr auto kWindowWaitTimeout = std::chrono::minutes(5);

using WinHttpUtil::CancelableRequest;
using WinHttpUtil::WinHttpHandle;

std::atomic<bool> checkStarted{false};
std::atomic<bool> shuttingDown{false};
std::mutex stateMutex;
std::condition_variable shutdownCv;
std::shared_ptr<CancelableRequest> activeRequest;
std::mutex threadMutex;
std::thread workerThread;

struct CancelableRequestHandle {
    std::shared_ptr<CancelableRequest> req;
    bool registered = false;

    explicit CancelableRequestHandle(HINTERNET h)
        : req(h ? std::make_shared<CancelableRequest>(h) : nullptr) {}
    ~CancelableRequestHandle() { Close(); }

    CancelableRequestHandle(const CancelableRequestHandle&) = delete;
    CancelableRequestHandle& operator=(const CancelableRequestHandle&) = delete;
    explicit operator bool() const { return req != nullptr; }

    [[nodiscard]] HINTERNET Get() const { return req ? req->Get() : nullptr; }

    bool RegisterAsActive() {
        if (!req) return false;
        std::scoped_lock lock(stateMutex);
        if (shuttingDown.load(std::memory_order_acquire)) return false;
        activeRequest = req;
        registered = true;
        return true;
    }

    void Close() {
        if (registered) {
            std::scoped_lock lock(stateMutex);
            if (activeRequest == req) {
                activeRequest.reset();
            }
            registered = false;
        }
        if (req) {
            req->Close();
            req.reset();
        }
    }
};

struct RemoteNotice {
    std::string id;
    bool once = true;
    std::wstring title;
    std::wstring message;
    std::wstring warning;
    std::wstring url;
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

std::wstring_view TrimWideAscii(std::wstring_view s) {
    while (!s.empty() && s.front() <= 0x20) s.remove_prefix(1);
    while (!s.empty() && s.back() <= 0x20) s.remove_suffix(1);
    return s;
}

bool StartsWithInsensitive(std::wstring_view text, std::wstring_view prefix) {
    if (text.size() < prefix.size()) return false;
    for (size_t i = 0; i < prefix.size(); ++i) {
        if (std::towlower(text[i]) != std::towlower(prefix[i])) return false;
    }
    return true;
}

bool IsSafeTagChar(wchar_t ch) {
    return (ch >= L'0' && ch <= L'9') || (ch >= L'A' && ch <= L'Z') || (ch >= L'a' && ch <= L'z') ||
           ch == L'.' || ch == L'-' || ch == L'_' || ch == L'+';
}

bool IsSafeAllowedUrl(std::string_view url) {
    if (url.size() <= kAllowedUrlPrefix.size() || url.size() > kMaxUrlLength) return false;
    if (!url.starts_with(kAllowedUrlPrefix)) return false;
    for (unsigned char ch : url) {
        if (ch < 0x21 || ch > 0x7E) return false;
        if (ch == '"' || ch == '<' || ch == '>' || ch == '\\' || ch == '`') return false;
    }
    return true;
}

std::optional<std::wstring> ExtractTagFromLocation(std::wstring_view location) {
    location = TrimWideAscii(location);
    if (StartsWithInsensitive(location, kTagUrlPrefix)) {
        location.remove_prefix(kTagUrlPrefix.size());
    } else if (StartsWithInsensitive(location, kTagPathPrefix)) {
        location.remove_prefix(kTagPathPrefix.size());
    } else {
        return std::nullopt;
    }

    const size_t cut = location.find_first_of(L"/?#");
    if (cut != std::wstring_view::npos) {
        location = location.substr(0, cut);
    }
    if (location.empty() || location.size() > kMaxTagLength || location == L"." || location == L"..") {
        return std::nullopt;
    }
    for (wchar_t ch : location) {
        if (!IsSafeTagChar(ch)) return std::nullopt;
    }
    return std::wstring(location);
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

std::optional<int> CompareDateVersions(std::string_view lhs, std::string_view rhs) {
    const auto lhsParts = ParseDateVersion(lhs);
    const auto rhsParts = ParseDateVersion(rhs);
    if (lhsParts.empty() || rhsParts.empty()) return std::nullopt;

    const size_t count = std::max(lhsParts.size(), rhsParts.size());
    for (size_t i = 0; i < count; ++i) {
        const uint32_t l = (i < lhsParts.size()) ? lhsParts[i] : 0;
        const uint32_t r = (i < rhsParts.size()) ? rhsParts[i] : 0;
        if (l != r) return (l > r) ? 1 : -1;
    }
    return 0;
}

bool IsRemoteNewer(std::string_view remoteTag, std::string_view localTag) {
    const auto cmp = CompareDateVersions(remoteTag, localTag);
    return cmp && *cmp > 0;
}

const wchar_t* WinHttpErrorHint(DWORD err) {
    switch (err) {
    case ERROR_WINHTTP_TIMEOUT: return L"timeout";
    case ERROR_WINHTTP_NAME_NOT_RESOLVED: return L"dns unresolved";
    case ERROR_WINHTTP_CANNOT_CONNECT: return L"cannot connect";
    case ERROR_WINHTTP_CONNECTION_ERROR: return L"connection error";
    case ERROR_WINHTTP_SECURE_FAILURE: return L"tls failure";
    case ERROR_WINHTTP_OPERATION_CANCELLED: return L"cancelled";
    case ERROR_WINHTTP_AUTODETECTION_FAILED: return L"auto-proxy failed";
    case ERROR_WINHTTP_UNABLE_TO_DOWNLOAD_SCRIPT: return L"pac download failed";
    case ERROR_WINHTTP_BAD_AUTO_PROXY_SCRIPT: return L"bad pac script";
    default: return L"winhttp error";
    }
}

bool IsAutoProxyError(DWORD err) {
    return err == ERROR_WINHTTP_AUTODETECTION_FAILED ||
           err == ERROR_WINHTTP_UNABLE_TO_DOWNLOAD_SCRIPT ||
           err == ERROR_WINHTTP_BAD_AUTO_PROXY_SCRIPT ||
           err == ERROR_WINHTTP_UNRECOGNIZED_SCHEME;
}

WinHttpHandle OpenHttpSession(DWORD accessType) {
    const std::wstring userAgent = std::format(L"GkmSuite/{}", kVersionWide);
    WinHttpHandle session{
        WinHttpOpen(userAgent.c_str(), accessType, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0)
    };
    if (!session && accessType == WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY) {
        session.handle = WinHttpOpen(
            userAgent.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
            WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0
        );
    }
    if (session) {
        WinHttpSetTimeouts(
            session.handle, kConnectTimeoutMs, kConnectTimeoutMs,
            kTransferTimeoutMs, kTransferTimeoutMs
        );
    }
    return session;
}

std::optional<std::wstring> QueryHeaderWide(HINTERNET request, DWORD infoLevel) {
    DWORD sizeBytes = 0;
    if (WinHttpQueryHeaders(request, infoLevel, WINHTTP_HEADER_NAME_BY_INDEX, nullptr, &sizeBytes,
                            WINHTTP_NO_HEADER_INDEX) ||
        GetLastError() != ERROR_INSUFFICIENT_BUFFER || sizeBytes == 0 || sizeBytes > kMaxLocationBytes) {
        return std::nullopt;
    }

    std::wstring buf(sizeBytes / sizeof(wchar_t), L'\0');
    if (!WinHttpQueryHeaders(request, infoLevel, WINHTTP_HEADER_NAME_BY_INDEX, buf.data(), &sizeBytes,
                             WINHTTP_NO_HEADER_INDEX)) {
        return std::nullopt;
    }
    buf.resize(sizeBytes / sizeof(wchar_t));
    while (!buf.empty() && buf.back() == L'\0') buf.pop_back();
    return buf;
}

enum class FetchStatus {
    Ok,
    RetryNoProxy,
    Failed,
};

struct TagFetchResult {
    FetchStatus status = FetchStatus::Failed;
    std::wstring tag;
};

struct BodyFetchResult {
    FetchStatus status = FetchStatus::Failed;
    std::string body;
};

TagFetchResult FetchLatestReleaseTagOnce(DWORD accessType) {
    WinHttpHandle session = OpenHttpSession(accessType);
    if (!session) {
        log_write<kLog>(L"[update] WinHttpOpen failed: {}\n", GetLastError());
        return {};
    }

    WinHttpHandle connect{
        WinHttpConnect(session.handle, kGithubHost, INTERNET_DEFAULT_HTTPS_PORT, 0)
    };
    if (!connect) {
        log_write<kLog>(L"[update] WinHttpConnect failed: {}\n", GetLastError());
        return {};
    }

    CancelableRequestHandle request{WinHttpOpenRequest(
        connect.handle, L"HEAD", kLatestReleasePath, nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE
    )};
    if (!request) {
        log_write<kLog>(L"[update] WinHttpOpenRequest failed: {}\n", GetLastError());
        return {};
    }

    DWORD disableFeature = WINHTTP_DISABLE_REDIRECTS;
    if (HINTERNET req = request.Get();
        !req || !WinHttpSetOption(req, WINHTTP_OPTION_DISABLE_FEATURE, &disableFeature, sizeof(disableFeature))) {
        log_write<kLog>(L"[update] Failed to disable redirects: {}\n", GetLastError());
        return {};
    }

    if (!request.RegisterAsActive()) return {};

    HINTERNET req = request.Get();
    if (!req) return {};
    if (!WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(req, nullptr)) {
        const DWORD err = GetLastError();
        if (shuttingDown.load(std::memory_order_acquire)) return {};
        log_write<kLog>(L"[update] Release check failed: {} ({})\n", err, WinHttpErrorHint(err));
        if (accessType != WINHTTP_ACCESS_TYPE_NO_PROXY && IsAutoProxyError(err)) {
            return {FetchStatus::RetryNoProxy, {}};
        }
        return {};
    }

    req = request.Get();
    if (!req || shuttingDown.load(std::memory_order_acquire)) return {};

    DWORD statusCode = 0;
    DWORD statusSize = sizeof(statusCode);
    if (!WinHttpQueryHeaders(
            req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX
        )) {
        log_write<kLog>(L"[update] WinHttpQueryHeaders failed: {}\n", GetLastError());
        return {};
    }

    if (statusCode != 301 && statusCode != 302 && statusCode != 303 &&
        statusCode != 307 && statusCode != 308) {
        log_write<kLog>(L"[update] Unexpected GitHub HTTP status {}\n", statusCode);
        return {};
    }

    req = request.Get();
    if (!req) return {};
    const auto location = QueryHeaderWide(req, WINHTTP_QUERY_LOCATION);
    if (!location) {
        log_write<kLog>(L"[update] Redirect missing Location header\n");
        return {};
    }

    auto tag = ExtractTagFromLocation(*location);
    if (!tag) {
        log_write<kLog>(L"[update] No release tag found in redirect target\n");
        return {};
    }

    return {FetchStatus::Ok, std::move(*tag)};
}

std::optional<std::wstring> FetchLatestReleaseTag() {
    TagFetchResult res = FetchLatestReleaseTagOnce(WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY);
    if (res.status == FetchStatus::RetryNoProxy && !shuttingDown.load(std::memory_order_acquire)) {
        log_write<kLog>(L"[update] Retrying release check without system proxy\n");
        res = FetchLatestReleaseTagOnce(WINHTTP_ACCESS_TYPE_NO_PROXY);
    }
    if (res.status == FetchStatus::Ok) {
        return std::move(res.tag);
    }
    return std::nullopt;
}

BodyFetchResult FetchNoticeJsonOnce(DWORD accessType) {
    WinHttpHandle session = OpenHttpSession(accessType);
    if (!session) {
        log_write<kLog>(L"[notice] WinHttpOpen failed: {}\n", GetLastError());
        return {};
    }

    WinHttpHandle connect{
        WinHttpConnect(session.handle, kRawHost, INTERNET_DEFAULT_HTTPS_PORT, 0)
    };
    if (!connect) {
        log_write<kLog>(L"[notice] WinHttpConnect failed: {}\n", GetLastError());
        return {};
    }

    CancelableRequestHandle request{WinHttpOpenRequest(
        connect.handle, L"GET", kNoticePath, nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE
    )};
    if (!request) {
        log_write<kLog>(L"[notice] WinHttpOpenRequest failed: {}\n", GetLastError());
        return {};
    }

    if (!request.RegisterAsActive()) return {};

    HINTERNET req = request.Get();
    if (!req) return {};
    if (!WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(req, nullptr)) {
        const DWORD err = GetLastError();
        if (shuttingDown.load(std::memory_order_acquire)) return {};
        log_write<kLog>(L"[notice] Request failed: {} ({})\n", err, WinHttpErrorHint(err));
        if (accessType != WINHTTP_ACCESS_TYPE_NO_PROXY && IsAutoProxyError(err)) {
            return {FetchStatus::RetryNoProxy, {}};
        }
        return {};
    }

    req = request.Get();
    if (!req || shuttingDown.load(std::memory_order_acquire)) return {};

    DWORD statusCode = 0;
    DWORD statusSize = sizeof(statusCode);
    if (!WinHttpQueryHeaders(
            req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX
        )) {
        log_write<kLog>(L"[notice] WinHttpQueryHeaders failed: {}\n", GetLastError());
        return {};
    }
    if (statusCode == 404) {
        return {};
    }
    if (statusCode != 200) {
        log_write<kLog>(L"[notice] Unexpected HTTP status {}\n", statusCode);
        return {};
    }

    std::string body;
    for (;;) {
        req = request.Get();
        if (!req || shuttingDown.load(std::memory_order_acquire)) return {};
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(req, &available)) {
            if (!shuttingDown.load(std::memory_order_acquire)) {
                log_write<kLog>(L"[notice] WinHttpQueryDataAvailable failed: {}\n", GetLastError());
            }
            return {};
        }
        if (available == 0) break;
        if (body.size() + available > kMaxNoticeBytes) {
            log_write<kLog>(L"[notice] Response exceeded size cap\n");
            return {};
        }
        req = request.Get();
        if (!req || shuttingDown.load(std::memory_order_acquire)) return {};
        const size_t offset = body.size();
        body.resize(offset + available);
        DWORD readBytes = 0;
        if (!WinHttpReadData(req, body.data() + offset, available, &readBytes)) {
            if (!shuttingDown.load(std::memory_order_acquire)) {
                log_write<kLog>(L"[notice] WinHttpReadData failed: {}\n", GetLastError());
            }
            return {};
        }
        body.resize(offset + readBytes);
        if (readBytes == 0) break;
    }

    return {FetchStatus::Ok, std::move(body)};
}

std::optional<std::string> FetchNoticeJson() {
    BodyFetchResult res = FetchNoticeJsonOnce(WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY);
    if (res.status == FetchStatus::RetryNoProxy && !shuttingDown.load(std::memory_order_acquire)) {
        log_write<kLog>(L"[notice] Retrying without system proxy\n");
        res = FetchNoticeJsonOnce(WINHTTP_ACCESS_TYPE_NO_PROXY);
    }
    if (res.status == FetchStatus::Ok) {
        return std::move(res.body);
    }
    return std::nullopt;
}

std::filesystem::path DismissedNoticePath() {
    return std::filesystem::path(DllDir()) / CONFIG_DIR / kDismissedNoticeFile;
}

std::string ReadDismissedNoticeId() {
    std::ifstream ifs(DismissedNoticePath(), std::ios::binary);
    if (!ifs) return {};
    std::string content(kMaxNoticeIdLength + 16, '\0');
    ifs.read(content.data(), static_cast<std::streamsize>(content.size()));
    content.resize(static_cast<size_t>(ifs.gcount()));
    return std::string(TrimAscii(content));
}

void SaveDismissedNoticeId(std::string_view id) {
    const auto path = DismissedNoticePath();
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (ofs) {
        ofs.write(id.data(), static_cast<std::streamsize>(id.size()));
    }
}

std::string ReadJsonString(const nlohmann::json& obj, const char* key) {
    const auto it = obj.find(key);
    if (it != obj.end() && it->is_string()) {
        return it->get<std::string>();
    }
    return {};
}

std::optional<RemoteNotice> ParseRemoteNotice(std::string_view payload) {
    const auto doc = nlohmann::json::parse(payload, nullptr, false);
    if (doc.is_discarded() || !doc.is_object() || doc.empty()) {
        return std::nullopt;
    }
    if (doc.contains("enabled") && doc["enabled"].is_boolean() && !doc["enabled"].get<bool>()) {
        return std::nullopt;
    }

    const std::string id = std::string(TrimAscii(ReadJsonString(doc, "id")));
    if (id.empty() || id.size() > kMaxNoticeIdLength) {
        return std::nullopt;
    }

    const std::string minVer = ReadJsonString(doc, "min_version");
    if (!minVer.empty()) {
        const auto cmp = CompareDateVersions(kVersionUtf8, minVer);
        if (!cmp || *cmp < 0) return std::nullopt;
    }

    const std::string maxVer = ReadJsonString(doc, "max_version");
    if (!maxVer.empty()) {
        const auto cmp = CompareDateVersions(kVersionUtf8, maxVer);
        if (!cmp || *cmp > 0) return std::nullopt;
    }

    const bool zh = Lang::IsChinese();
    const char* primaryKey = zh ? "zh" : "en";
    const char* fallbackKey = zh ? "en" : "zh";
    const nlohmann::json* locObj = nullptr;
    std::string messageUtf8;
    for (const char* key : {primaryKey, fallbackKey}) {
        if (doc.contains(key) && doc[key].is_object()) {
            std::string candidate = ReadJsonString(doc[key], "message");
            if (!candidate.empty()) {
                locObj = &doc[key];
                messageUtf8 = std::move(candidate);
                break;
            }
        }
    }
    if (!locObj) return std::nullopt;

    const std::string titleUtf8 = ReadJsonString(*locObj, "title");
    const std::string warningUtf8 = ReadJsonString(*locObj, "warning");
    const std::string urlUtf8 = std::string(TrimAscii(ReadJsonString(doc, "url")));

    RemoteNotice notice;
    notice.id = id;
    notice.once = !(doc.contains("once") && doc["once"].is_boolean() && !doc["once"].get<bool>());
    notice.title = titleUtf8.empty() ? std::wstring(Lang::Text::NoticeTitleRemote) : utf8_to_wstr(titleUtf8);
    notice.message = utf8_to_wstr(messageUtf8);
    if (!warningUtf8.empty()) {
        notice.warning = utf8_to_wstr(warningUtf8);
    }
    if (IsSafeAllowedUrl(urlUtf8)) {
        notice.url = utf8_to_wstr(urlUtf8);
    }
    return notice;
}

bool WaitForVisibleGameWindow() {
    const auto deadline = std::chrono::steady_clock::now() + kWindowWaitTimeout;
    std::unique_lock lock(stateMutex);
    while (!shuttingDown.load(std::memory_order_acquire)) {
        lock.unlock();
        HWND hwnd = GetHWnd();
        RECT rc{};
        if (hwnd && IsWindow(hwnd) && IsWindowVisible(hwnd) && !IsIconic(hwnd) &&
            GetClientRect(hwnd, &rc) && rc.right > rc.left && rc.bottom > rc.top) {
            return true;
        }
        lock.lock();
        if (shuttingDown.load(std::memory_order_acquire)) return false;
        if (std::chrono::steady_clock::now() >= deadline) return false;
        shutdownCv.wait_for(lock, kWindowWaitPollInterval, [] {
            return shuttingDown.load(std::memory_order_acquire);
        });
    }
    return false;
}

bool TryShowRemoteNotice() {
    const auto payload = FetchNoticeJson();
    if (!payload || shuttingDown.load(std::memory_order_acquire)) return false;

    const auto notice = ParseRemoteNotice(*payload);
    if (!notice) return false;

    if (notice->once && ReadDismissedNoticeId() == notice->id) {
        log_write<kLog>(L"[notice] Already dismissed (id={})\n", utf8_to_wstr(notice->id));
        return false;
    }

    log_write<kLog>(L"[notice] Showing remote notice (id={}, once={})\n", utf8_to_wstr(notice->id), notice->once);
    if (!WaitForVisibleGameWindow()) return false;
    if (shuttingDown.load(std::memory_order_acquire)) return false;

    std::function<void()> onUserClose;
    if (notice->once) {
        onUserClose = [noticeId = notice->id] {
            SaveDismissedNoticeId(noticeId);
        };
    }

    if (!notice->url.empty()) {
        const std::wstring targetUrl = notice->url;
        NotifyDialog::ShowConfirm(
            notice->title, notice->message, notice->warning,
            [targetUrl] {
                ShellExecuteW(
                    nullptr, L"open", targetUrl.c_str(),
                    nullptr, nullptr, SW_SHOWNORMAL
                );
            },
            Lang::Text::NoticeViewDetails, Lang::Text::Ok,
            {}, std::move(onUserClose)
        );
    } else {
        NotifyDialog::ShowNotice(
            notice->title, notice->message, Lang::Text::Ok, notice->warning, std::move(onUserClose)
        );
    }
    return true;
}

void RunUpdateCheckWorker() {
    (void)TryShowRemoteNotice();
    if (shuttingDown.load(std::memory_order_acquire)) {
        return;
    }

    const auto remoteTagW = FetchLatestReleaseTag();
    if (!remoteTagW || shuttingDown.load(std::memory_order_acquire)) return;

    std::string remoteTagAscii;
    remoteTagAscii.reserve(remoteTagW->size());
    for (wchar_t ch : *remoteTagW) {
        remoteTagAscii.push_back(static_cast<char>(ch));
    }

    if (!IsRemoteNewer(remoteTagAscii, kVersionUtf8)) {
        log_write<kLog>(L"[update] Up to date (local={}, latest={})\n", kVersionWide, *remoteTagW);
        return;
    }

    const std::wstring releaseUrl = std::format(L"{}{}", kTagUrlPrefix, *remoteTagW);
    log_write<kLog>(L"[update] New version available: {} (current {})\n", *remoteTagW, kVersionWide);

    if (!WaitForVisibleGameWindow()) return;
    if (shuttingDown.load(std::memory_order_acquire)) return;

    const std::wstring msg = Lang::IsChinese()
        ? std::format(L"检测到新版本 {}（当前版本 {}），是否前往 GitHub 下载？", *remoteTagW, kVersionWide)
        : std::format(L"A new version {} is available (current {}). Open GitHub Releases?", *remoteTagW, kVersionWide);

    NotifyDialog::ShowConfirm(
        Lang::Text::NoticeTitleUpdateAvailable, msg, {},
        [releaseUrl] {
            ShellExecuteW(
                nullptr, L"open", releaseUrl.c_str(),
                nullptr, nullptr, SW_SHOWNORMAL
            );
        },
        Lang::Text::UpdateDownload, Lang::Text::UpdateLater
    );
}

const bool regWindowAttached = [] {
    HookEngine::AddWindowAttachedSink(ScheduleUpdateCheck);
    return true;
}();

} // namespace

void ScheduleUpdateCheck() {
    if (!Config::enabled || !Config::checkUpdateOnStartup) return;
    if (shuttingDown.load(std::memory_order_acquire)) return;
    if (checkStarted.exchange(true, std::memory_order_acq_rel)) return;

    std::scoped_lock lock(threadMutex);
    if (shuttingDown.load(std::memory_order_acquire)) return;

    log_write<kLog>(L"[update] Checking remote notice & GitHub releases (current={})\n", kVersionWide);
    workerThread = std::thread(RunUpdateCheckWorker);
}

void Shutdown(bool isProcessTerminate) {
    shuttingDown.store(true, std::memory_order_release);
    if (isProcessTerminate) return;

    std::shared_ptr<CancelableRequest> toCancel;
    {
        std::scoped_lock lock(stateMutex);
        toCancel = std::exchange(activeRequest, nullptr);
    }
    shutdownCv.notify_all();
    if (toCancel) {
        toCancel->Close();
    }

    std::thread toFinish;
    {
        std::scoped_lock lock(threadMutex);
        toFinish = std::move(workerThread);
    }
    if (toFinish.joinable()) {
        toFinish.join();
    }
}

} // namespace Version
