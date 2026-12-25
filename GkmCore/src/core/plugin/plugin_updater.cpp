/**
 * @file plugin_updater.cpp
 * @brief Generic host-side package updater for external DLL plugins.
 *
 * Key Mechanisms:
 * - Self-Describing Packages: Reads local <rootDir>/plugin.json without loading the DLL,
 *   keeping plugin metadata decoupled from the C ABI and supporting multi-file zip packages.
 * - Zero-Latency Startup Promotion: ApplyStagedPackage() extracts <rootDir>/.staged/package.zip
 *   purely from local disk before LoadLibraryExW so unified MinHook installation never waits on HTTP.
 * - Silent Background Staging: Checks remote manifest.json in the background, verifies SHA-256
 *   via Windows CNG BCrypt and zip safety (Zip Slip guard) via miniz, then stages for next launch.
 */

#include "core/plugin/plugin_updater.hpp"

#include "core/util/lang.hpp"
#include "core/util/log.hpp"
#include "core/util/platform.hpp"
#include "core/util/winhttp_handle.hpp"
#include "view/dialog/notify_dialog.hpp"
#include "view/toast/toast_overlay.hpp"

#include <bcrypt.h>
#include <miniz.h>
#include <nlohmann/json.hpp>
#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace PluginUpdater {
namespace {

constexpr bool kLog = true;
constexpr DWORD kConnectTimeoutMs = 4000;
constexpr DWORD kTransferTimeoutMs = 15000;
constexpr size_t kMaxManifestBytes = 64 * 1024;
constexpr size_t kMaxPackageBytes = 64 * 1024 * 1024;
constexpr uint64_t kMaxUnpackedBytes = 128ull * 1024ull * 1024ull;
constexpr mz_uint kMaxZipEntries = 512u;
constexpr wchar_t kUserAgent[] = L"GkmSuite-PluginUpdater/1.0";
constexpr wchar_t kPluginJsonFilename[] = L"plugin.json";
constexpr wchar_t kOverrideFilename[] = L"plugin_update.json";
constexpr wchar_t kDismissedNoticeFilename[] = L"dismissed_notice.txt";
constexpr size_t kMaxNoticeIdLength = 64;
constexpr wchar_t kStagedDirName[] = L".staged";
constexpr wchar_t kStagedZipName[] = L"package.zip";
constexpr wchar_t kStagedTempName[] = L"package.zip.tmp";
constexpr wchar_t kStagedVersionName[] = L"version.txt";

using WinHttpUtil::CancelableRequest;
using WinHttpUtil::WinHttpHandle;

struct TargetInfo {
    std::string pluginId;
    std::string currentVersion;
    uint32_t hostAbiVersion = 0u;
    std::string defaultManifestUrl;
    std::filesystem::path rootDir;
};

struct RegisteredTarget {
    TargetInfo info;
    StatusSnapshot status;
};

std::mutex stateMutex;
std::unordered_map<std::string, RegisteredTarget> targets;
std::atomic<bool> shuttingDown{false};
std::mutex activeHttpMutex;
std::vector<std::shared_ptr<CancelableRequest>> activeRequests;
std::mutex workerMutex;
std::vector<std::thread> workers;

std::string TrimAscii(std::string_view sv) {
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front()))) sv.remove_prefix(1);
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back()))) sv.remove_suffix(1);
    return std::string(sv);
}

std::string ToLowerAscii(std::string_view sv) {
    std::string out(sv);
    for (char& ch : out) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return out;
}

bool IsValidSha256Hex(std::string_view hex) noexcept {
    if (hex.size() != 64) return false;
    for (char ch : hex) {
        const bool isHex = (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F');
        if (!isHex) return false;
    }
    return true;
}

std::filesystem::path StagedVersionPath(const std::filesystem::path& rootDir) {
    return StagedDirPath(rootDir) / kStagedVersionName;
}

std::filesystem::path StagedTempPath(const std::filesystem::path& rootDir) {
    return StagedDirPath(rootDir) / kStagedTempName;
}

std::string ReadSmallTextFile(const std::filesystem::path& path) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) return {};
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return TrimAscii(oss.str());
}

void WriteSmallTextFile(const std::filesystem::path& path, std::string_view text) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (ofs) {
        ofs.write(text.data(), static_cast<std::streamsize>(text.size()));
    }
}

std::string ReadOverrideManifestUrl(const std::filesystem::path& rootDir) {
    const std::string raw = ReadSmallTextFile(rootDir / kOverrideFilename);
    if (raw.empty()) return {};
    const auto doc = nlohmann::json::parse(raw, nullptr, false);
    if (doc.is_discarded() || !doc.is_object()) return {};
    if (auto it = doc.find("manifest_url"); it != doc.end() && it->is_string()) {
        return TrimAscii(it->get<std::string>());
    }
    return {};
}

std::string ReadCachedManifestUrl(const std::filesystem::path& rootDir) {
    const std::string raw = ReadSmallTextFile(rootDir / kOverrideFilename);
    if (raw.empty()) return {};
    const auto doc = nlohmann::json::parse(raw, nullptr, false);
    if (doc.is_discarded() || !doc.is_object()) return {};
    if (auto it = doc.find("cached_manifest_url"); it != doc.end() && it->is_string()) {
        return TrimAscii(it->get<std::string>());
    }
    return {};
}

void PersistCachedManifestUrl(const std::filesystem::path& rootDir, std::string_view url) {
    if (!IsUsableManifestUrl(url)) return;
    const std::filesystem::path path = rootDir / kOverrideFilename;
    nlohmann::json doc = nlohmann::json::object();
    const std::string raw = ReadSmallTextFile(path);
    if (!raw.empty()) {
        auto parsed = nlohmann::json::parse(raw, nullptr, false);
        if (!parsed.is_discarded() && parsed.is_object()) {
            doc = std::move(parsed);
        }
    }
    if (doc.contains("cached_manifest_url") && doc["cached_manifest_url"].is_string() &&
        doc["cached_manifest_url"].get<std::string>() == url) {
        return;
    }
    doc["cached_manifest_url"] = std::string(url);
    WriteSmallTextFile(path, doc.dump(2));
}

RemoteStatus ParseRemoteStatusString(std::string_view raw) noexcept {
    const std::string lower = ToLowerAscii(TrimAscii(raw));
    if (lower == "disabled") return RemoteStatus::Disabled;
    if (lower == "deprecated") return RemoteStatus::Deprecated;
    return RemoteStatus::Active;
}

const char* RemoteStatusToString(RemoteStatus status) noexcept {
    switch (status) {
    case RemoteStatus::Disabled: return "disabled";
    case RemoteStatus::Deprecated: return "deprecated";
    default: return "active";
    }
}

struct PersistedRemoteDisable {
    RemoteStatus status = RemoteStatus::Active;
    std::string maxVersion;
};

PersistedRemoteDisable ReadPersistedRemoteDisable(const std::filesystem::path& rootDir) {
    PersistedRemoteDisable out{};
    const std::string raw = ReadSmallTextFile(rootDir / kOverrideFilename);
    if (raw.empty()) return out;
    const auto doc = nlohmann::json::parse(raw, nullptr, false);
    if (doc.is_discarded() || !doc.is_object()) return out;
    if (auto it = doc.find("remote_status"); it != doc.end() && it->is_string()) {
        out.status = ParseRemoteStatusString(it->get<std::string>());
    }
    if (auto it = doc.find("remote_disable_max_version"); it != doc.end() && it->is_string()) {
        out.maxVersion = TrimAscii(it->get<std::string>());
    }
    return out;
}

void PersistRemoteDisable(
    const std::filesystem::path& rootDir,
    RemoteStatus status,
    std::string_view disableMaxVersion
) {
    const std::filesystem::path path = rootDir / kOverrideFilename;
    nlohmann::json doc = nlohmann::json::object();
    const std::string raw = ReadSmallTextFile(path);
    if (!raw.empty()) {
        auto parsed = nlohmann::json::parse(raw, nullptr, false);
        if (!parsed.is_discarded() && parsed.is_object()) {
            doc = std::move(parsed);
        }
    }

    if (status == RemoteStatus::Active) {
        if (!doc.contains("remote_status") && !doc.contains("remote_disable_max_version")) {
            return;
        }
        doc.erase("remote_status");
        doc.erase("remote_disable_max_version");
    } else {
        doc["remote_status"] = RemoteStatusToString(status);
        if (!disableMaxVersion.empty()) {
            doc["remote_disable_max_version"] = std::string(disableMaxVersion);
        } else {
            doc.erase("remote_disable_max_version");
        }
    }
    WriteSmallTextFile(path, doc.dump(2));
}

bool VersionAffectedByDisable(std::string_view currentVersion, std::string_view disableMaxVersion) noexcept {
    if (disableMaxVersion.empty() || currentVersion.empty()) return true;
    const auto cmp = CompareVersions(currentVersion, disableMaxVersion);
    return !cmp || *cmp <= 0;
}

// Normalizes a zip entry name and rejects Zip Slip traversal or absolute paths.
std::optional<std::string> SanitizeZipEntryPath(std::string_view raw) {
    if (raw.empty()) return std::nullopt;
    std::string normalized(raw);
    std::replace(normalized.begin(), normalized.end(), '\\', '/');
    if (normalized.front() == '/') return std::nullopt;
    if (normalized.find(':') != std::string::npos) return std::nullopt;

    std::vector<std::string_view> parts;
    size_t pos = 0;
    while (pos < normalized.size()) {
        size_t slash = normalized.find('/', pos);
        if (slash == std::string::npos) slash = normalized.size();
        const std::string_view part(normalized.data() + pos, slash - pos);
        if (part == "..") return std::nullopt;
        if (!part.empty() && part != ".") {
            parts.push_back(part);
        }
        pos = (slash < normalized.size()) ? slash + 1 : normalized.size();
    }
    if (parts.empty()) return std::nullopt;

    std::string joined;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) joined.push_back('/');
        joined.append(parts[i]);
    }
    return joined;
}

// Detects an optional single wrapper directory containing plugin.json (e.g. "pkg/plugin.json").
std::string DetectCommonPackagePrefix(const std::vector<std::string>& fileEntries) {
    std::string candidate;
    for (const std::string& path : fileEntries) {
        if (path == "plugin.json") return {};
        const size_t slash = path.find('/');
        if (slash == std::string::npos) return {};
        const std::string top = path.substr(0, slash + 1);
        if (candidate.empty()) {
            candidate = top;
        } else if (candidate != top) {
            return {};
        }
    }
    if (candidate.empty()) return {};
    const std::string expectedMeta = candidate + "plugin.json";
    if (std::find(fileEntries.begin(), fileEntries.end(), expectedMeta) != fileEntries.end()) {
        return candidate;
    }
    return {};
}

struct ParsedUrl {
    std::wstring host;
    std::wstring pathAndQuery;
    INTERNET_PORT port = INTERNET_DEFAULT_HTTPS_PORT;
};

std::optional<ParsedUrl> CrackHttpsUrl(std::string_view urlUtf8) {
    if (!IsUsableManifestUrl(urlUtf8)) return std::nullopt;
    const std::wstring urlW = utf8_to_wstr(urlUtf8);

    URL_COMPONENTSW comps{};
    comps.dwStructSize = sizeof(comps);
    comps.dwSchemeLength = static_cast<DWORD>(-1);
    comps.dwHostNameLength = static_cast<DWORD>(-1);
    comps.dwUrlPathLength = static_cast<DWORD>(-1);
    comps.dwExtraInfoLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(urlW.c_str(), static_cast<DWORD>(urlW.size()), 0, &comps)) {
        return std::nullopt;
    }
    if (comps.nScheme != INTERNET_SCHEME_HTTPS || !comps.lpszHostName || comps.dwHostNameLength == 0) {
        return std::nullopt;
    }

    ParsedUrl out;
    out.host.assign(comps.lpszHostName, comps.dwHostNameLength);
    out.port = comps.nPort;
    if (comps.lpszUrlPath && comps.dwUrlPathLength > 0) {
        out.pathAndQuery.assign(comps.lpszUrlPath, comps.dwUrlPathLength);
    } else {
        out.pathAndQuery = L"/";
    }
    if (comps.lpszExtraInfo && comps.dwExtraInfoLength > 0) {
        out.pathAndQuery.append(comps.lpszExtraInfo, comps.dwExtraInfoLength);
    }
    return out;
}

struct ActiveRequestHandle {
    std::shared_ptr<CancelableRequest> req;
    bool registered = false;

    explicit ActiveRequestHandle(HINTERNET h)
        : req(h ? std::make_shared<CancelableRequest>(h) : nullptr) {}
    ~ActiveRequestHandle() { Close(); }

    ActiveRequestHandle(const ActiveRequestHandle&) = delete;
    ActiveRequestHandle& operator=(const ActiveRequestHandle&) = delete;
    explicit operator bool() const { return req != nullptr; }

    [[nodiscard]] HINTERNET Get() const { return req ? req->Get() : nullptr; }

    bool Register() {
        if (!req) return false;
        std::scoped_lock lock(activeHttpMutex);
        if (shuttingDown.load(std::memory_order_acquire)) return false;
        activeRequests.push_back(req);
        registered = true;
        return true;
    }

    void Close() {
        if (registered) {
            std::scoped_lock lock(activeHttpMutex);
            std::erase(activeRequests, req);
            registered = false;
        }
        if (req) {
            req->Close();
            req.reset();
        }
    }
};

enum class HttpFetchStatus {
    Ok,
    RetryNoProxy,
    Failed,
};

struct MemoryFetchResult {
    HttpFetchStatus status = HttpFetchStatus::Failed;
    std::string body;
    std::string error;
};

MemoryFetchResult HttpGetBytesOnce(std::string_view urlUtf8, DWORD accessType, size_t maxBytes) {
    if (shuttingDown.load(std::memory_order_acquire)) {
        return {HttpFetchStatus::Failed, {}, "shutting down"};
    }
    const auto parsed = CrackHttpsUrl(urlUtf8);
    if (!parsed) {
        return {HttpFetchStatus::Failed, {}, "invalid https url"};
    }

    WinHttpHandle session(WinHttpOpen(kUserAgent, accessType, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session) {
        return {HttpFetchStatus::Failed, {}, "WinHttpOpen failed"};
    }
    WinHttpSetTimeouts(session.handle, kConnectTimeoutMs, kConnectTimeoutMs, kTransferTimeoutMs, kTransferTimeoutMs);

    WinHttpHandle connect(WinHttpConnect(session.handle, parsed->host.c_str(), parsed->port, 0));
    if (!connect) {
        return {HttpFetchStatus::Failed, {}, "WinHttpConnect failed"};
    }

    ActiveRequestHandle request(WinHttpOpenRequest(
        connect.handle, L"GET", parsed->pathAndQuery.c_str(), nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE
    ));
    if (!request) {
        return {HttpFetchStatus::Failed, {}, "WinHttpOpenRequest failed"};
    }
    if (!request.Register()) {
        return {HttpFetchStatus::Failed, {}, "shutting down"};
    }

    HINTERNET req = request.Get();
    if (!req) {
        return {HttpFetchStatus::Failed, {}, "cancelled"};
    }
    if (!WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(req, nullptr)) {
        const DWORD err = GetLastError();
        if (shuttingDown.load(std::memory_order_acquire)) {
            return {HttpFetchStatus::Failed, {}, "cancelled"};
        }
        if (accessType == WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY &&
            (err == ERROR_WINHTTP_AUTODETECTION_FAILED || err == ERROR_WINHTTP_UNABLE_TO_DOWNLOAD_SCRIPT ||
             err == ERROR_WINHTTP_CANNOT_CONNECT || err == ERROR_WINHTTP_TIMEOUT)) {
            return {HttpFetchStatus::RetryNoProxy, {}, "proxy retry"};
        }
        return {HttpFetchStatus::Failed, {}, std::format("HTTP error {}", err)};
    }

    req = request.Get();
    if (!req || shuttingDown.load(std::memory_order_acquire)) {
        return {HttpFetchStatus::Failed, {}, "cancelled"};
    }
    DWORD statusCode = 0;
    DWORD statusSize = sizeof(statusCode);
    if (!WinHttpQueryHeaders(
            req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX
        ) || statusCode != 200) {
        return {HttpFetchStatus::Failed, {}, std::format("HTTP status {}", statusCode)};
    }

    std::string body;
    for (;;) {
        req = request.Get();
        if (!req || shuttingDown.load(std::memory_order_acquire)) {
            return {HttpFetchStatus::Failed, {}, "cancelled"};
        }
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(req, &available)) {
            return {HttpFetchStatus::Failed, {}, "WinHttpQueryDataAvailable failed"};
        }
        if (available == 0) break;
        if (body.size() + available > maxBytes) {
            return {HttpFetchStatus::Failed, {}, "response exceeded size limit"};
        }
        req = request.Get();
        if (!req || shuttingDown.load(std::memory_order_acquire)) {
            return {HttpFetchStatus::Failed, {}, "cancelled"};
        }
        const size_t offset = body.size();
        body.resize(offset + available);
        DWORD readBytes = 0;
        if (!WinHttpReadData(req, body.data() + offset, available, &readBytes)) {
            return {HttpFetchStatus::Failed, {}, "WinHttpReadData failed"};
        }
        body.resize(offset + readBytes);
        if (readBytes == 0) break;
    }

    return {HttpFetchStatus::Ok, std::move(body), {}};
}

MemoryFetchResult HttpGetBytes(std::string_view urlUtf8, size_t maxBytes) {
    MemoryFetchResult res = HttpGetBytesOnce(urlUtf8, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, maxBytes);
    if (res.status == HttpFetchStatus::RetryNoProxy && !shuttingDown.load(std::memory_order_acquire)) {
        res = HttpGetBytesOnce(urlUtf8, WINHTTP_ACCESS_TYPE_NO_PROXY, maxBytes);
    }
    return res;
}

template <typename ProgressFn>
HttpFetchStatus HttpDownloadFileOnce(
    std::string_view urlUtf8,
    const std::filesystem::path& destPath,
    DWORD accessType,
    ProgressFn&& onProgress,
    std::string& outError
) {
    if (shuttingDown.load(std::memory_order_acquire)) {
        outError = "shutting down";
        return HttpFetchStatus::Failed;
    }
    const auto parsed = CrackHttpsUrl(urlUtf8);
    if (!parsed) {
        outError = "invalid https url";
        return HttpFetchStatus::Failed;
    }

    WinHttpHandle session(WinHttpOpen(kUserAgent, accessType, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session) {
        outError = "WinHttpOpen failed";
        return HttpFetchStatus::Failed;
    }
    WinHttpSetTimeouts(session.handle, kConnectTimeoutMs, kConnectTimeoutMs, kTransferTimeoutMs, kTransferTimeoutMs);

    WinHttpHandle connect(WinHttpConnect(session.handle, parsed->host.c_str(), parsed->port, 0));
    if (!connect) {
        outError = "WinHttpConnect failed";
        return HttpFetchStatus::Failed;
    }

    ActiveRequestHandle request(WinHttpOpenRequest(
        connect.handle, L"GET", parsed->pathAndQuery.c_str(), nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE
    ));
    if (!request) {
        outError = "WinHttpOpenRequest failed";
        return HttpFetchStatus::Failed;
    }
    if (!request.Register()) {
        outError = "shutting down";
        return HttpFetchStatus::Failed;
    }

    HINTERNET req = request.Get();
    if (!req) {
        outError = "cancelled";
        return HttpFetchStatus::Failed;
    }
    if (!WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(req, nullptr)) {
        const DWORD err = GetLastError();
        if (shuttingDown.load(std::memory_order_acquire)) {
            outError = "cancelled";
            return HttpFetchStatus::Failed;
        }
        if (accessType == WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY &&
            (err == ERROR_WINHTTP_AUTODETECTION_FAILED || err == ERROR_WINHTTP_UNABLE_TO_DOWNLOAD_SCRIPT ||
             err == ERROR_WINHTTP_CANNOT_CONNECT || err == ERROR_WINHTTP_TIMEOUT)) {
            return HttpFetchStatus::RetryNoProxy;
        }
        outError = std::format("HTTP error {}", err);
        return HttpFetchStatus::Failed;
    }

    req = request.Get();
    if (!req || shuttingDown.load(std::memory_order_acquire)) {
        outError = "cancelled";
        return HttpFetchStatus::Failed;
    }
    DWORD statusCode = 0;
    DWORD statusSize = sizeof(statusCode);
    if (!WinHttpQueryHeaders(
            req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX
        ) || statusCode != 200) {
        outError = std::format("HTTP status {}", statusCode);
        return HttpFetchStatus::Failed;
    }

    req = request.Get();
    if (!req || shuttingDown.load(std::memory_order_acquire)) {
        outError = "cancelled";
        return HttpFetchStatus::Failed;
    }
    uint64_t totalBytes = 0;
    wchar_t lenBuf[32]{};
    DWORD lenBufBytes = sizeof(lenBuf);
    if (WinHttpQueryHeaders(
            req, WINHTTP_QUERY_CONTENT_LENGTH,
            WINHTTP_HEADER_NAME_BY_INDEX, lenBuf, &lenBufBytes, WINHTTP_NO_HEADER_INDEX
        )) {
        totalBytes = _wcstoui64(lenBuf, nullptr, 10);
    }
    if (totalBytes > kMaxPackageBytes) {
        outError = "remote package exceeds size limit";
        return HttpFetchStatus::Failed;
    }

    std::error_code ec;
    std::filesystem::create_directories(destPath.parent_path(), ec);
    std::ofstream ofs(destPath, std::ios::binary | std::ios::trunc);
    if (!ofs) {
        outError = "failed to open temp file";
        return HttpFetchStatus::Failed;
    }

    std::vector<char> buf(64uz * 1024);
    uint64_t written = 0;
    for (;;) {
        req = request.Get();
        if (!req || shuttingDown.load(std::memory_order_acquire)) {
            outError = "cancelled";
            return HttpFetchStatus::Failed;
        }
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(req, &available)) {
            outError = "WinHttpQueryDataAvailable failed";
            return HttpFetchStatus::Failed;
        }
        if (available == 0) break;

        req = request.Get();
        if (!req || shuttingDown.load(std::memory_order_acquire)) {
            outError = "cancelled";
            return HttpFetchStatus::Failed;
        }
        DWORD toRead = static_cast<DWORD>(std::min<size_t>(available, buf.size()));
        DWORD readBytes = 0;
        if (!WinHttpReadData(req, buf.data(), toRead, &readBytes)) {
            outError = "WinHttpReadData failed";
            return HttpFetchStatus::Failed;
        }
        if (readBytes == 0) break;

        written += readBytes;
        if (written > kMaxPackageBytes) {
            outError = "download exceeded size limit";
            return HttpFetchStatus::Failed;
        }
        ofs.write(buf.data(), static_cast<std::streamsize>(readBytes));
        if (!ofs) {
            outError = "disk write failed";
            return HttpFetchStatus::Failed;
        }
        if (totalBytes > 0) {
            const float progress = std::clamp(
                static_cast<float>(static_cast<double>(written) / static_cast<double>(totalBytes)), 0.0f, 1.0f
            );
            onProgress(progress);
        } else {
            onProgress(-1.0f);
        }
    }

    ofs.flush();
    if (!ofs || written == 0) {
        outError = "empty download";
        return HttpFetchStatus::Failed;
    }
    onProgress(1.0f);
    return HttpFetchStatus::Ok;
}

template <typename ProgressFn>
bool HttpDownloadFile(
    std::string_view urlUtf8,
    const std::filesystem::path& destPath,
    ProgressFn&& onProgress,
    std::string& outError
) {
    HttpFetchStatus status = HttpDownloadFileOnce(
        urlUtf8, destPath, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, onProgress, outError
    );
    if (status == HttpFetchStatus::RetryNoProxy && !shuttingDown.load(std::memory_order_acquire)) {
        status = HttpDownloadFileOnce(
            urlUtf8, destPath, WINHTTP_ACCESS_TYPE_NO_PROXY, onProgress, outError
        );
    }
    return status == HttpFetchStatus::Ok;
}

void SpawnBackgroundWorker(std::function<void()> fn) {
    std::scoped_lock lock(workerMutex);
    if (shuttingDown.load(std::memory_order_acquire)) return;
    workers.emplace_back([fn = std::move(fn)] {
        try {
            fn();
        } catch (...) {
            log_write<kLog>("[plugin_updater] background worker exception\n");
        }
    });
}

void RunSilentDownload(const std::string& pluginId, const TargetInfo& info, const ManifestInfo& manifest, bool manual) {
    {
        std::scoped_lock lock(stateMutex);
        auto it = targets.find(pluginId);
        if (it == targets.end() || it->second.status.downloading) return;
        it->second.status.downloading = true;
        it->second.status.progress = 0.0f;
        it->second.status.lastError.clear();
    }

    const std::filesystem::path tempPath = StagedTempPath(info.rootDir);
    const std::filesystem::path stagedPath = StagedPackagePath(info.rootDir);
    const std::filesystem::path stagedVerPath = StagedVersionPath(info.rootDir);

    bool downloaded = false;
    std::string lastError;
    for (const std::string& url : manifest.urls) {
        if (shuttingDown.load(std::memory_order_acquire)) break;
        std::error_code ec;
        std::filesystem::remove(tempPath, ec);
        lastError.clear();
        if (HttpDownloadFile(
                url, tempPath,
                [&pluginId](float pct) {
                    std::scoped_lock lock(stateMutex);
                    if (auto it = targets.find(pluginId); it != targets.end()) {
                        it->second.status.progress = pct;
                    }
                },
                lastError
            )) {
            downloaded = true;
            break;
        }
        log_write<kLog>("[plugin_updater] download failed from {}: {}\n", url, lastError);
    }

    if (downloaded && !manifest.sha256.empty()) {
        const std::string actual = ComputeSha256Hex(tempPath);
        if (actual.empty() || ToLowerAscii(actual) != ToLowerAscii(manifest.sha256)) {
            downloaded = false;
            lastError = "SHA-256 verification failed";
            log_write<kLog>(
                "[plugin_updater] SHA-256 mismatch for {} (expected={}, actual={})\n",
                pluginId, manifest.sha256, actual
            );
        }
    }

    if (downloaded) {
        std::string zipErr;
        if (!ValidateZipPackage(tempPath, &zipErr)) {
            downloaded = false;
            lastError = zipErr.empty() ? "invalid zip package" : zipErr;
            log_write<kLog>("[plugin_updater] zip validation failed for {}: {}\n", pluginId, lastError);
        }
    }

    if (!downloaded) {
        std::error_code ec;
        std::filesystem::remove(tempPath, ec);
        {
            std::scoped_lock lock(stateMutex);
            if (auto it = targets.find(pluginId); it != targets.end()) {
                it->second.status.downloading = false;
                it->second.status.progress = -1.0f;
                it->second.status.lastError = lastError;
            }
        }
        if (manual && !shuttingDown.load(std::memory_order_acquire)) {
            const std::wstring msg = Lang::IsChinese()
                ? L"插件包下载或校验失败，请查看 gkmhook.log"
                : L"Plugin package download or verification failed";
            GlobalToast::ShowWithTag(L"plugin-update", msg, GlobalToast::Tone::Warning, 2800u);
        }
        return;
    }

    if (!MoveFileExW(tempPath.c_str(), stagedPath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const DWORD err = GetLastError();
        std::error_code ec;
        std::filesystem::remove(tempPath, ec);
        {
            std::scoped_lock lock(stateMutex);
            if (auto it = targets.find(pluginId); it != targets.end()) {
                it->second.status.downloading = false;
                it->second.status.progress = -1.0f;
                it->second.status.lastError = std::format("stage rename failed ({})", err);
            }
        }
        return;
    }
    WriteSmallTextFile(stagedVerPath, manifest.version);

    {
        std::scoped_lock lock(stateMutex);
        if (auto it = targets.find(pluginId); it != targets.end()) {
            it->second.status.downloading = false;
            it->second.status.updatePending = true;
            it->second.status.stagedVersion = manifest.version;
            it->second.status.progress = 1.0f;
            it->second.status.lastError.clear();
        }
    }

    log_write<kLog>("[plugin_updater] silently staged {} v{} for next launch\n", pluginId, manifest.version);
    if (!shuttingDown.load(std::memory_order_acquire)) {
        const std::wstring verW = utf8_to_wstr(manifest.version);
        const std::wstring msg = Lang::IsChinese()
            ? std::format(L"插件新版本 v{} 已就绪，下次启动自动更新", verW)
            : std::format(L"Plugin v{} staged; will apply on next launch", verW);
        GlobalToast::ShowWithTag(L"plugin-update", msg, GlobalToast::Tone::Success, 3200u);
    }
}

void MaybeShowPluginNotice(const TargetInfo& info, const NoticeInfo& notice) {
    if (notice.id.empty()) return;

    if (!notice.minVersion.empty() && !info.currentVersion.empty()) {
        const auto cmp = CompareVersions(info.currentVersion, notice.minVersion);
        if (!cmp || *cmp < 0) return;
    }
    if (!notice.maxVersion.empty() && !info.currentVersion.empty()) {
        const auto cmp = CompareVersions(info.currentVersion, notice.maxVersion);
        if (!cmp || *cmp > 0) return;
    }

    const std::filesystem::path dismissedPath = info.rootDir / kDismissedNoticeFilename;
    if (notice.once && ReadSmallTextFile(dismissedPath) == notice.id) {
        return;
    }

    const bool zh = Lang::IsChinese();
    const std::string& msgUtf8 = zh
        ? (!notice.messageZh.empty() ? notice.messageZh : notice.messageEn)
        : (!notice.messageEn.empty() ? notice.messageEn : notice.messageZh);
    if (msgUtf8.empty()) return;

    const std::string& titleUtf8 = zh
        ? (!notice.titleZh.empty() ? notice.titleZh : notice.titleEn)
        : (!notice.titleEn.empty() ? notice.titleEn : notice.titleZh);
    const std::string& warnUtf8 = zh
        ? (!notice.warningZh.empty() ? notice.warningZh : notice.warningEn)
        : (!notice.warningEn.empty() ? notice.warningEn : notice.warningZh);

    const std::wstring titleW = titleUtf8.empty()
        ? std::wstring(Lang::Text::NoticeTitleRemote)
        : utf8_to_wstr(titleUtf8);
    const std::wstring msgW = utf8_to_wstr(msgUtf8);
    const std::wstring warnW = warnUtf8.empty() ? std::wstring{} : utf8_to_wstr(warnUtf8);

    std::function<void()> onUserClose;
    if (notice.once) {
        onUserClose = [dismissedPath, noticeId = notice.id] {
            WriteSmallTextFile(dismissedPath, noticeId);
        };
    }

    if (IsUsableManifestUrl(notice.url)) {
        const std::wstring urlW = utf8_to_wstr(notice.url);
        const std::wstring openText = zh ? L"查看详情" : L"Open Link";
        NotifyDialog::ShowConfirm(
            titleW, msgW, warnW,
            [urlW] {
                ShellExecuteW(nullptr, L"open", urlW.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            },
            openText,
            Lang::Text::Ok,
            {},
            std::move(onUserClose)
        );
    } else {
        NotifyDialog::ShowNotice(titleW, msgW, Lang::Text::Ok, warnW, std::move(onUserClose));
    }
}

void RunCheckWorker(std::string pluginId, bool manual) {
    TargetInfo info{};
    std::string effectiveUrl;
    std::string stagedVersion;
    {
        std::scoped_lock lock(stateMutex);
        auto it = targets.find(pluginId);
        if (it == targets.end()) return;
        info = it->second.info;
        effectiveUrl = it->second.status.manifestUrl;
        stagedVersion = it->second.status.stagedVersion;
    }

    // Re-read local override and plugin.json so manual checks see live edits without restarting.
    if (const std::string overrideUrl = ReadOverrideManifestUrl(info.rootDir); IsUsableManifestUrl(overrideUrl)) {
        effectiveUrl = overrideUrl;
    } else if (const auto pkg = ReadLocalPackageInfo(info.rootDir); pkg && IsUsableManifestUrl(pkg->manifestUrl)) {
        effectiveUrl = pkg->manifestUrl;
    } else if (!IsUsableManifestUrl(effectiveUrl)) {
        if (const std::string cachedUrl = ReadCachedManifestUrl(info.rootDir); IsUsableManifestUrl(cachedUrl)) {
            effectiveUrl = cachedUrl;
        }
    }

    if (!IsUsableManifestUrl(effectiveUrl)) {
        {
            std::scoped_lock lock(stateMutex);
            if (auto it = targets.find(pluginId); it != targets.end()) {
                it->second.status.checking = false;
                it->second.status.configured = false;
            }
        }
        if (manual) {
            const std::wstring msg = Lang::IsChinese()
                ? L"尚未配置插件更新源（可在 plugin.json 或 plugin_update.json 指定）"
                : L"Plugin update source not configured";
            GlobalToast::ShowWithTag(L"plugin-update", msg, GlobalToast::Tone::Neutral, 2600u);
        }
        return;
    }

    const MemoryFetchResult res = HttpGetBytes(effectiveUrl, kMaxManifestBytes);
    if (res.status != HttpFetchStatus::Ok) {
        log_write<kLog>("[plugin_updater] manifest fetch failed for {}: {}\n", pluginId, res.error);
        {
            std::scoped_lock lock(stateMutex);
            if (auto it = targets.find(pluginId); it != targets.end()) {
                it->second.status.checking = false;
                it->second.status.lastError = res.error;
            }
        }
        if (manual && !shuttingDown.load(std::memory_order_acquire)) {
            const std::wstring msg = Lang::IsChinese()
                ? L"插件更新检查失败，请检查网络或更新源地址"
                : L"Plugin update check failed";
            GlobalToast::ShowWithTag(L"plugin-update", msg, GlobalToast::Tone::Warning, 2400u);
        }
        return;
    }

    const auto manifest = ParseManifestJson(res.body);
    if (!manifest) {
        log_write<kLog>("[plugin_updater] invalid manifest JSON for {}\n", pluginId);
        {
            std::scoped_lock lock(stateMutex);
            if (auto it = targets.find(pluginId); it != targets.end()) {
                it->second.status.checking = false;
                it->second.status.lastError = "invalid manifest JSON";
            }
        }
        if (manual && !shuttingDown.load(std::memory_order_acquire)) {
            const std::wstring msg = Lang::IsChinese() ? L"插件更新清单格式无效" : L"Invalid plugin manifest";
            GlobalToast::ShowWithTag(L"plugin-update", msg, GlobalToast::Tone::Warning, 2400u);
        }
        return;
    }

    PersistCachedManifestUrl(info.rootDir, effectiveUrl);

    if (manifest->notice && !shuttingDown.load(std::memory_order_acquire)) {
        MaybeShowPluginNotice(info, *manifest->notice);
    }

    const bool disableApplies =
        (manifest->remoteStatus != RemoteStatus::Active) &&
        VersionAffectedByDisable(info.currentVersion, manifest->disableMaxVersion);

    if (disableApplies) {
        PersistRemoteDisable(info.rootDir, manifest->remoteStatus, manifest->disableMaxVersion);
        log_write<kLog>(
            "[plugin_updater] {} marked {} by remote manifest (current={}, maxVersion={})\n",
            pluginId, RemoteStatusToString(manifest->remoteStatus), info.currentVersion, manifest->disableMaxVersion
        );
    } else if (manifest->remoteStatus == RemoteStatus::Active) {
        PersistRemoteDisable(info.rootDir, RemoteStatus::Active, {});
    }

    const bool hasPackage = !manifest->version.empty() && !manifest->urls.empty();
    const bool packageOverridesDisable =
        hasPackage &&
        manifest->remoteStatus == RemoteStatus::Disabled &&
        !manifest->disableMaxVersion.empty() &&
        !VersionAffectedByDisable(manifest->version, manifest->disableMaxVersion);
    const bool allowPackageUpdate =
        hasPackage && (!disableApplies || packageOverridesDisable);

    const bool abiTooNew = allowPackageUpdate && (manifest->abiVersion != 0u && manifest->abiVersion > info.hostAbiVersion);
    const std::string& baselineVer = !stagedVersion.empty() ? stagedVersion : info.currentVersion;
    const auto cmp = (!allowPackageUpdate)
        ? std::optional<int>{0}
        : (baselineVer.empty() ? std::optional<int>{1} : CompareVersions(manifest->version, baselineVer));
    const bool isNewer = allowPackageUpdate && cmp.has_value() && *cmp > 0;

    {
        std::scoped_lock lock(stateMutex);
        if (auto it = targets.find(pluginId); it != targets.end()) {
            it->second.status.checking = false;
            it->second.status.configured = true;
            it->second.status.manifestUrl = effectiveUrl;
            it->second.status.latestVersion = manifest->version;
            it->second.status.remoteStatus = disableApplies ? manifest->remoteStatus : RemoteStatus::Active;
            it->second.status.remoteDisabled = disableApplies;
            it->second.status.abiIncompatible = abiTooNew;
            it->second.status.lastError.clear();
        }
    }

    if (shuttingDown.load(std::memory_order_acquire)) return;

    if (!allowPackageUpdate) {
        if (manual && disableApplies) {
            const std::wstring msg = (manifest->remoteStatus == RemoteStatus::Deprecated)
                ? (Lang::IsChinese() ? L"该插件已被远程标记为弃用，下次启动将不再加载" : L"Plugin is deprecated and will not load on next launch")
                : (Lang::IsChinese() ? L"该插件已被远程临时停用，下次启动生效" : L"Plugin is remotely disabled for next launch");
            GlobalToast::ShowWithTag(L"plugin-update", msg, GlobalToast::Tone::Warning, 2800u);
        }
        return;
    }

    if (!isNewer) {
        log_write<kLog>(
            "[plugin_updater] {} is up to date (current={}, latest={})\n",
            pluginId, baselineVer, manifest->version
        );
        if (manual) {
            const std::wstring verW = utf8_to_wstr(baselineVer);
            const std::wstring msg = Lang::IsChinese()
                ? std::format(L"插件已是最新版本 (v{})", verW)
                : std::format(L"Plugin is up to date (v{})", verW);
            GlobalToast::ShowWithTag(L"plugin-update", msg, GlobalToast::Tone::Success, 2200u);
        }
        return;
    }

    if (abiTooNew) {
        log_write<kLog>(
            "[plugin_updater] {} v{} requires host ABI {} (current host ABI {})\n",
            pluginId, manifest->version, manifest->abiVersion, info.hostAbiVersion
        );
        const std::wstring verW = utf8_to_wstr(manifest->version);
        const std::wstring title = Lang::IsChinese() ? L"需要更新 GkmSuite 主程序" : L"GkmSuite Update Required";
        const std::wstring msg = Lang::IsChinese()
            ? std::format(L"检测到插件新版本 v{}，但该版本需要更新的 GkmSuite 主程序（ABI v{}）。请先更新主程序。", verW, manifest->abiVersion)
            : std::format(L"Plugin v{} requires a newer GkmSuite host (ABI v{}). Please update GkmSuite first.", verW, manifest->abiVersion);
        NotifyDialog::ShowNotice(title, msg, Lang::Text::Ok, {});
        return;
    }

    // Compatible update: download and stage silently in the background for next launch.
    RunSilentDownload(pluginId, info, *manifest, manual);
}

std::vector<uint64_t> ParseVersionParts(std::string_view raw) {
    std::string trimmed = TrimAscii(raw);
    if (!trimmed.empty() && (trimmed.front() == 'v' || trimmed.front() == 'V')) {
        trimmed.erase(trimmed.begin());
    }
    if (const size_t sep = trimmed.find_first_of("-+"); sep != std::string::npos) {
        trimmed.resize(sep);
    }
    if (trimmed.empty()) return {};

    std::vector<uint64_t> parts;
    size_t pos = 0;
    while (pos < trimmed.size()) {
        size_t dot = trimmed.find('.', pos);
        if (dot == std::string::npos) dot = trimmed.size();
        const std::string_view token(trimmed.data() + pos, dot - pos);
        if (token.empty()) return {};
        uint64_t val = 0;
        for (char ch : token) {
            if (!std::isdigit(static_cast<unsigned char>(ch))) return {};
            val = val * 10u + static_cast<uint64_t>(ch - '0');
        }
        parts.push_back(val);
        pos = (dot < trimmed.size()) ? dot + 1 : trimmed.size();
    }
    return parts;
}

} // namespace

bool IsUsableManifestUrl(std::string_view url) noexcept {
    while (!url.empty() && std::isspace(static_cast<unsigned char>(url.front()))) url.remove_prefix(1);
    while (!url.empty() && std::isspace(static_cast<unsigned char>(url.back()))) url.remove_suffix(1);
    if (url.size() <= 8 || !url.starts_with("https://")) return false;
    if (url.find('<') != std::string_view::npos || url.find('>') != std::string_view::npos) return false;
    if (url.find("placeholder") != std::string_view::npos) return false;
    return true;
}

std::optional<int> CompareVersions(std::string_view lhs, std::string_view rhs) noexcept {
    const auto a = ParseVersionParts(lhs);
    const auto b = ParseVersionParts(rhs);
    if (a.empty() || b.empty()) return std::nullopt;
    const size_t n = std::max(a.size(), b.size());
    for (size_t i = 0; i < n; ++i) {
        const uint64_t va = (i < a.size()) ? a[i] : 0u;
        const uint64_t vb = (i < b.size()) ? b[i] : 0u;
        if (va != vb) return va < vb ? -1 : 1;
    }
    return 0;
}

std::optional<LocalPackageInfo> ReadLocalPackageInfo(const std::filesystem::path& rootDir) {
    const std::string raw = ReadSmallTextFile(rootDir / kPluginJsonFilename);
    if (raw.empty()) return std::nullopt;

    const auto doc = nlohmann::json::parse(raw, nullptr, false);
    if (doc.is_discarded() || !doc.is_object()) return std::nullopt;

    LocalPackageInfo out{};
    auto readStr = [&](const char* key, std::string& dst) {
        if (auto it = doc.find(key); it != doc.end() && it->is_string()) {
            dst = TrimAscii(it->get<std::string>());
        }
    };
    readStr("id", out.id);
    readStr("name", out.name);
    readStr("nameEn", out.nameEn);
    readStr("version", out.version);
    if (auto it = doc.find("abiVersion"); it != doc.end() && it->is_number_unsigned()) {
        out.abiVersion = it->get<uint32_t>();
    } else if (auto it2 = doc.find("abi_version"); it2 != doc.end() && it2->is_number_unsigned()) {
        out.abiVersion = it2->get<uint32_t>();
    }
    readStr("entry", out.entry);
    readStr("manifestUrl", out.manifestUrl);
    if (out.manifestUrl.empty()) {
        readStr("manifest_url", out.manifestUrl);
    }
    readStr("description", out.description);
    readStr("descriptionEn", out.descriptionEn);
    readStr("license", out.license);
    readStr("upstream", out.upstream);
    readStr("dataSource", out.dataSource);
    readStr("homepage", out.homepage);
    return out;
}

std::optional<ManifestInfo> ParseManifestJson(std::string_view payload) {
    const auto doc = nlohmann::json::parse(payload, nullptr, false);
    if (doc.is_discarded() || !doc.is_object()) return std::nullopt;

    if (doc.contains("enabled") && doc["enabled"].is_boolean() && !doc["enabled"].get<bool>()) {
        return std::nullopt;
    }

    ManifestInfo out{};
    if (auto it = doc.find("version"); it != doc.end() && it->is_string()) {
        out.version = TrimAscii(it->get<std::string>());
        if (!out.version.empty() && ParseVersionParts(out.version).empty()) {
            return std::nullopt;
        }
    }

    if (auto it = doc.find("abiVersion"); it != doc.end() && it->is_number_unsigned()) {
        out.abiVersion = it->get<uint32_t>();
    } else if (auto it2 = doc.find("abi_version"); it2 != doc.end() && it2->is_number_unsigned()) {
        out.abiVersion = it2->get<uint32_t>();
    }

    if (auto it = doc.find("sha256"); it != doc.end() && it->is_string()) {
        const std::string hex = ToLowerAscii(TrimAscii(it->get<std::string>()));
        if (!hex.empty()) {
            if (!IsValidSha256Hex(hex)) return std::nullopt;
            out.sha256 = hex;
        }
    }

    if (auto it = doc.find("urls"); it != doc.end() && it->is_array()) {
        for (const auto& entry : *it) {
            if (entry.is_string()) {
                const std::string u = TrimAscii(entry.get<std::string>());
                if (IsUsableManifestUrl(u)) {
                    out.urls.push_back(u);
                }
            }
        }
    }
    if (out.urls.empty()) {
        if (auto it = doc.find("url"); it != doc.end() && it->is_string()) {
            const std::string u = TrimAscii(it->get<std::string>());
            if (IsUsableManifestUrl(u)) {
                out.urls.push_back(u);
            }
        }
    }

    if (auto it = doc.find("changelog"); it != doc.end() && it->is_object()) {
        if (auto zh = it->find("zh"); zh != it->end() && zh->is_string()) {
            out.changelogZh = zh->get<std::string>();
        }
        if (auto en = it->find("en"); en != it->end() && en->is_string()) {
            out.changelogEn = en->get<std::string>();
        }
    }

    if (auto it = doc.find("notice"); it != doc.end() && it->is_object()) {
        const auto& nObj = *it;
        const bool noticeEnabled = !(nObj.contains("enabled") && nObj["enabled"].is_boolean() && !nObj["enabled"].get<bool>());
        if (noticeEnabled) {
            NoticeInfo n{};
            if (auto idIt = nObj.find("id"); idIt != nObj.end() && idIt->is_string()) {
                n.id = TrimAscii(idIt->get<std::string>());
            }
            if (!n.id.empty() && n.id.size() <= kMaxNoticeIdLength) {
                if (auto onceIt = nObj.find("once"); onceIt != nObj.end() && onceIt->is_boolean()) {
                    n.once = onceIt->get<bool>();
                }
                if (auto minIt = nObj.find("min_version"); minIt != nObj.end() && minIt->is_string()) {
                    n.minVersion = TrimAscii(minIt->get<std::string>());
                }
                if (auto maxIt = nObj.find("max_version"); maxIt != nObj.end() && maxIt->is_string()) {
                    n.maxVersion = TrimAscii(maxIt->get<std::string>());
                }
                if (auto urlIt = nObj.find("url"); urlIt != nObj.end() && urlIt->is_string()) {
                    const std::string u = TrimAscii(urlIt->get<std::string>());
                    if (IsUsableManifestUrl(u)) {
                        n.url = u;
                    }
                }
                auto readLocale = [&](const char* key, std::string& title, std::string& message, std::string& warning) {
                    if (auto locIt = nObj.find(key); locIt != nObj.end() && locIt->is_object()) {
                        if (auto t = locIt->find("title"); t != locIt->end() && t->is_string()) title = t->get<std::string>();
                        if (auto m = locIt->find("message"); m != locIt->end() && m->is_string()) message = m->get<std::string>();
                        if (auto w = locIt->find("warning"); w != locIt->end() && w->is_string()) warning = w->get<std::string>();
                    }
                };
                readLocale("zh", n.titleZh, n.messageZh, n.warningZh);
                readLocale("en", n.titleEn, n.messageEn, n.warningEn);
                if (!n.messageZh.empty() || !n.messageEn.empty()) {
                    out.notice = std::move(n);
                }
            }
        }
    }

    if (auto it = doc.find("status"); it != doc.end() && it->is_string()) {
        out.remoteStatus = ParseRemoteStatusString(it->get<std::string>());
    }
    if (auto it = doc.find("disableMaxVersion"); it != doc.end() && it->is_string()) {
        out.disableMaxVersion = TrimAscii(it->get<std::string>());
    } else if (auto it2 = doc.find("disable_max_version"); it2 != doc.end() && it2->is_string()) {
        out.disableMaxVersion = TrimAscii(it2->get<std::string>());
    }

    const bool hasPackage = !out.version.empty() && !out.urls.empty();
    if (!hasPackage && !out.notice.has_value() && out.remoteStatus == RemoteStatus::Active) {
        return std::nullopt;
    }
    return out;
}

std::string ComputeSha256Hex(const std::filesystem::path& filePath) {
    std::ifstream ifs(filePath, std::ios::binary);
    if (!ifs) return {};

    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    DWORD hashObjLen = 0;
    DWORD hashLen = 0;
    DWORD cbData = 0;

    auto cleanup = [&] {
        if (hash) BCryptDestroyHash(hash);
        if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    };

    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) {
        cleanup();
        return {};
    }
    if (BCryptGetProperty(alg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&hashObjLen), sizeof(hashObjLen), &cbData, 0) != 0 ||
        BCryptGetProperty(alg, BCRYPT_HASH_LENGTH, reinterpret_cast<PUCHAR>(&hashLen), sizeof(hashLen), &cbData, 0) != 0 ||
        hashLen != 32) {
        cleanup();
        return {};
    }

    std::vector<UCHAR> hashObj(hashObjLen);
    if (BCryptCreateHash(alg, &hash, hashObj.data(), hashObjLen, nullptr, 0, 0) != 0) {
        cleanup();
        return {};
    }

    std::vector<char> buf(64uz * 1024);
    while (ifs) {
        ifs.read(buf.data(), static_cast<std::streamsize>(buf.size()));
        const std::streamsize got = ifs.gcount();
        if (got > 0) {
            if (BCryptHashData(hash, reinterpret_cast<PUCHAR>(buf.data()), static_cast<ULONG>(got), 0) != 0) {
                cleanup();
                return {};
            }
        }
    }

    std::array<UCHAR, 32> digest{};
    if (BCryptFinishHash(hash, digest.data(), static_cast<ULONG>(digest.size()), 0) != 0) {
        cleanup();
        return {};
    }
    cleanup();

    static constexpr char kHex[] = "0123456789abcdef";
    std::string hex;
    hex.reserve(64);
    for (UCHAR b : digest) {
        hex.push_back(kHex[(b >> 4) & 0xF]);
        hex.push_back(kHex[b & 0xF]);
    }
    return hex;
}

bool ValidateZipPackage(const std::filesystem::path& zipPath, std::string* outError) {
    mz_zip_archive zip{};
    const std::string zipUtf8 = wstr_to_utf8(zipPath.wstring());
    if (!mz_zip_reader_init_file(&zip, zipUtf8.c_str(), 0)) {
        if (outError) *outError = "failed to open zip archive";
        return false;
    }

    const mz_uint numFiles = mz_zip_reader_get_num_files(&zip);
    if (numFiles == 0 || numFiles > kMaxZipEntries) {
        mz_zip_reader_end(&zip);
        if (outError) *outError = "invalid zip entry count";
        return false;
    }

    uint64_t totalUnpacked = 0;
    size_t regularFiles = 0;
    for (mz_uint i = 0; i < numFiles; ++i) {
        mz_zip_archive_file_stat stat{};
        if (!mz_zip_reader_file_stat(&zip, i, &stat)) {
            mz_zip_reader_end(&zip);
            if (outError) *outError = "failed to stat zip entry";
            return false;
        }
        if (mz_zip_reader_is_file_a_directory(&zip, i)) continue;
        if (!SanitizeZipEntryPath(stat.m_filename).has_value()) {
            mz_zip_reader_end(&zip);
            if (outError) *outError = "unsafe path in zip archive";
            return false;
        }
        totalUnpacked += stat.m_uncomp_size;
        if (totalUnpacked > kMaxUnpackedBytes) {
            mz_zip_reader_end(&zip);
            if (outError) *outError = "unpacked zip exceeds size limit";
            return false;
        }
        ++regularFiles;
    }

    mz_zip_reader_end(&zip);
    if (regularFiles == 0) {
        if (outError) *outError = "zip archive has no files";
        return false;
    }
    return true;
}

std::filesystem::path StagedDirPath(const std::filesystem::path& rootDir) {
    return rootDir / kStagedDirName;
}

std::filesystem::path StagedPackagePath(const std::filesystem::path& rootDir) {
    return StagedDirPath(rootDir) / kStagedZipName;
}

bool ApplyStagedPackage(const std::filesystem::path& rootDir) {
    const std::filesystem::path zipPath = StagedPackagePath(rootDir);
    std::error_code ec;
    if (!std::filesystem::is_regular_file(zipPath, ec)) {
        return false;
    }

    std::string zipErr;
    if (!ValidateZipPackage(zipPath, &zipErr)) {
        log_write<kLog>("[plugin_updater] discarding invalid staged package: {}\n", zipErr);
        std::filesystem::remove_all(StagedDirPath(rootDir), ec);
        return false;
    }

    mz_zip_archive zip{};
    const std::string zipUtf8 = wstr_to_utf8(zipPath.wstring());
    if (!mz_zip_reader_init_file(&zip, zipUtf8.c_str(), 0)) {
        return false;
    }

    struct EntryInfo {
        mz_uint index = 0;
        std::string sanitizedPath;
    };
    std::vector<EntryInfo> entries;
    std::vector<std::string> sanitizedPaths;
    const mz_uint numFiles = mz_zip_reader_get_num_files(&zip);
    for (mz_uint i = 0; i < numFiles; ++i) {
        if (mz_zip_reader_is_file_a_directory(&zip, i)) continue;
        mz_zip_archive_file_stat stat{};
        if (!mz_zip_reader_file_stat(&zip, i, &stat)) {
            mz_zip_reader_end(&zip);
            return false;
        }
        const auto clean = SanitizeZipEntryPath(stat.m_filename);
        if (!clean) {
            mz_zip_reader_end(&zip);
            return false;
        }
        sanitizedPaths.push_back(*clean);
        entries.push_back({i, *clean});
    }

    const std::string stripPrefix = DetectCommonPackagePrefix(sanitizedPaths);
    bool allOk = true;
    for (const EntryInfo& entry : entries) {
        std::string rel = entry.sanitizedPath;
        if (!stripPrefix.empty() && rel.starts_with(stripPrefix)) {
            rel.erase(0, stripPrefix.size());
        }
        if (rel.empty()) continue;

        const std::filesystem::path destPath = rootDir / std::filesystem::path(utf8_to_wstr(rel));
        std::filesystem::create_directories(destPath.parent_path(), ec);
        const std::filesystem::path tmpDest = std::filesystem::path(destPath).concat(L".extracting");

        size_t unpackedSize = 0;
        void* heapBuf = mz_zip_reader_extract_to_heap(&zip, entry.index, &unpackedSize, 0);
        if (!heapBuf) {
            log_write<kLog>("[plugin_updater] failed to extract zip entry: {}\n", rel);
            allOk = false;
            break;
        }

        bool writeOk = false;
        {
            std::ofstream ofs(tmpDest, std::ios::binary | std::ios::trunc);
            if (ofs) {
                if (unpackedSize > 0) {
                    ofs.write(static_cast<const char*>(heapBuf), static_cast<std::streamsize>(unpackedSize));
                }
                ofs.flush();
                writeOk = static_cast<bool>(ofs);
            }
        }
        mz_free(heapBuf);

        if (!writeOk || !MoveFileExW(tmpDest.c_str(), destPath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            std::filesystem::remove(tmpDest, ec);
            log_write<kLog>("[plugin_updater] failed to replace extracted file: {}\n", rel);
            allOk = false;
            break;
        }
    }

    mz_zip_reader_end(&zip);
    if (allOk) {
        std::filesystem::remove_all(StagedDirPath(rootDir), ec);
        log_write<kLog>(L"[plugin_updater] extracted staged plugin package into {}\n", rootDir.wstring());
    }
    return allOk;
}

bool IsPluginRemotelyDisabled(const std::filesystem::path& rootDir) {
    const PersistedRemoteDisable persisted = ReadPersistedRemoteDisable(rootDir);
    if (persisted.status == RemoteStatus::Active) return false;

    const auto pkg = ReadLocalPackageInfo(rootDir);
    const std::string curVer = pkg ? pkg->version : std::string{};
    return VersionAffectedByDisable(curVer, persisted.maxVersion);
}

std::string RegisterFromRootDir(
    const std::filesystem::path& rootDir,
    std::string_view fallbackPluginId,
    uint32_t hostAbiVersion
) {
    const auto pkg = ReadLocalPackageInfo(rootDir);
    TargetInfo target{};
    target.pluginId = (pkg && !pkg->id.empty()) ? pkg->id : std::string(fallbackPluginId);
    target.currentVersion = pkg ? pkg->version : std::string{};
    target.hostAbiVersion = hostAbiVersion;
    target.defaultManifestUrl = pkg ? pkg->manifestUrl : std::string{};
    target.rootDir = rootDir;

    std::string effectiveUrl = TrimAscii(target.defaultManifestUrl);
    if (const std::string overrideUrl = ReadOverrideManifestUrl(rootDir); IsUsableManifestUrl(overrideUrl)) {
        effectiveUrl = overrideUrl;
    } else if (!IsUsableManifestUrl(effectiveUrl)) {
        if (const std::string cachedUrl = ReadCachedManifestUrl(rootDir); IsUsableManifestUrl(cachedUrl)) {
            effectiveUrl = cachedUrl;
        }
    }

    const PersistedRemoteDisable persisted = ReadPersistedRemoteDisable(rootDir);
    const bool disabledNow =
        (persisted.status != RemoteStatus::Active) &&
        VersionAffectedByDisable(target.currentVersion, persisted.maxVersion);
    if (persisted.status != RemoteStatus::Active && !disabledNow) {
        // Installed version already exceeds disableMaxVersion; clear stale local flag.
        PersistRemoteDisable(rootDir, RemoteStatus::Active, {});
    }

    std::error_code ec;
    const bool hasStaged = std::filesystem::is_regular_file(StagedPackagePath(rootDir), ec);
    const std::string stagedVer = hasStaged ? ReadSmallTextFile(StagedVersionPath(rootDir)) : std::string{};

    RegisteredTarget entry{};
    entry.info = target;
    entry.status.pluginId = target.pluginId;
    entry.status.currentVersion = target.currentVersion;
    entry.status.stagedVersion = stagedVer;
    entry.status.manifestUrl = effectiveUrl;
    entry.status.remoteStatus = disabledNow ? persisted.status : RemoteStatus::Active;
    entry.status.remoteDisabled = disabledNow;
    entry.status.configured = IsUsableManifestUrl(effectiveUrl);
    entry.status.updatePending = hasStaged;

    {
        std::scoped_lock lock(stateMutex);
        targets[target.pluginId] = std::move(entry);
    }
    return target.pluginId;
}

void UnregisterAllForTest() {
    Shutdown(false);
    shuttingDown.store(false, std::memory_order_release);
    std::scoped_lock lock(stateMutex);
    targets.clear();
}

StatusSnapshot GetStatus(std::string_view pluginId) {
    std::scoped_lock lock(stateMutex);
    auto it = targets.find(std::string(pluginId));
    if (it == targets.end()) return {};
    return it->second.status;
}

bool CheckForUpdateAsync(std::string_view pluginId, bool manual) {
    if (shuttingDown.load(std::memory_order_acquire)) return false;

    std::string id(pluginId);
    {
        std::scoped_lock lock(stateMutex);
        auto it = targets.find(id);
        if (it == targets.end()) return false;
        if (it->second.status.checking || it->second.status.downloading) return false;
        if (!manual && !it->second.status.configured) {
            return false;
        }
        if (!manual && it->second.status.remoteStatus == RemoteStatus::Deprecated) {
            return false;
        }
        it->second.status.checking = true;
        it->second.status.lastError.clear();
    }

    SpawnBackgroundWorker([id = std::move(id), manual] {
        RunCheckWorker(id, manual);
    });
    return true;
}

void Shutdown(bool isProcessTerminate) {
    shuttingDown.store(true, std::memory_order_release);
    if (isProcessTerminate) return;

    std::vector<std::shared_ptr<CancelableRequest>> toCancel;
    {
        std::scoped_lock lock(activeHttpMutex);
        toCancel = std::move(activeRequests);
        activeRequests.clear();
    }
    for (const auto& req : toCancel) {
        if (req) req->Close();
    }

    std::vector<std::thread> toJoin;
    {
        std::scoped_lock lock(workerMutex);
        toJoin = std::move(workers);
        workers.clear();
    }
    for (auto& t : toJoin) {
        if (t.joinable()) t.join();
    }
}

} // namespace PluginUpdater
