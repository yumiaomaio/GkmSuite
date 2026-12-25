#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace PluginUpdater {

enum class RemoteStatus {
    Active = 0,
    Disabled = 1,
    Deprecated = 2,
};

struct LocalPackageInfo {
    std::string id;
    std::string name;
    std::string nameEn;
    std::string version;
    uint32_t abiVersion = 0u;
    std::string entry;
    std::string manifestUrl;
    std::string description;
    std::string descriptionEn;
    std::string license;
    std::string upstream;
    std::string dataSource;
    std::string homepage;
};

struct NoticeInfo {
    std::string id;
    bool once = true;
    std::string minVersion;
    std::string maxVersion;
    std::string titleZh;
    std::string messageZh;
    std::string warningZh;
    std::string titleEn;
    std::string messageEn;
    std::string warningEn;
    std::string url;
};

struct ManifestInfo {
    std::string version;
    uint32_t abiVersion = 0u;
    std::string sha256;
    std::vector<std::string> urls;
    std::string changelogZh;
    std::string changelogEn;
    std::optional<NoticeInfo> notice;
    RemoteStatus remoteStatus = RemoteStatus::Active;
    std::string disableMaxVersion;
};

struct StatusSnapshot {
    std::string pluginId;
    std::string currentVersion;
    std::string latestVersion;
    std::string stagedVersion;
    std::string manifestUrl;
    RemoteStatus remoteStatus = RemoteStatus::Active;
    bool remoteDisabled = false;
    bool configured = false;
    bool checking = false;
    bool downloading = false;
    bool updatePending = false;
    bool abiIncompatible = false;
    float progress = -1.0f;
    std::string lastError;
};

// Pure helpers exposed for deterministic offline unit testing.
[[nodiscard]] bool IsUsableManifestUrl(std::string_view url) noexcept;
[[nodiscard]] std::optional<int> CompareVersions(std::string_view lhs, std::string_view rhs) noexcept;
[[nodiscard]] std::optional<LocalPackageInfo> ReadLocalPackageInfo(const std::filesystem::path& rootDir);
[[nodiscard]] std::optional<ManifestInfo> ParseManifestJson(std::string_view payload);
[[nodiscard]] std::string ComputeSha256Hex(const std::filesystem::path& filePath);
[[nodiscard]] bool ValidateZipPackage(const std::filesystem::path& zipPath, std::string* outError = nullptr);
[[nodiscard]] bool IsPluginRemotelyDisabled(const std::filesystem::path& rootDir);

// Pure-local pre-LoadLibrary package staging helpers (zero network I/O).
[[nodiscard]] std::filesystem::path StagedDirPath(const std::filesystem::path& rootDir);
[[nodiscard]] std::filesystem::path StagedPackagePath(const std::filesystem::path& rootDir);
[[nodiscard]] bool ApplyStagedPackage(const std::filesystem::path& rootDir);

// Host-managed generic plugin updater lifecycle.
std::string RegisterFromRootDir(
    const std::filesystem::path& rootDir,
    std::string_view fallbackPluginId,
    uint32_t hostAbiVersion
);
void UnregisterAllForTest();
[[nodiscard]] StatusSnapshot GetStatus(std::string_view pluginId);
bool CheckForUpdateAsync(std::string_view pluginId, bool manual);
void Shutdown(bool isProcessTerminate = false);

} // namespace PluginUpdater
