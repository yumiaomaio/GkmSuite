#pragma once

#include "core/plugin/plugin_updater.hpp"

#include <gkm_plugin/abi.h>

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace PluginManager {

enum class LoadResult {
    Loaded = 0,
    MissingManifest,
    InvalidEntryPath,
    Missing,
    RemotelyDisabled,
    LoadLibraryFailed,
    MissingExport,
    AbiMismatch,
    StructTooSmall,
    InitFailed,
    AlreadyLoaded,
};

struct LoadedPluginInfo {
    std::string id;
    std::filesystem::path rootDir;
    std::filesystem::path logPath;
    const GkmPluginApi* api = nullptr;
    std::optional<PluginUpdater::LocalPackageInfo> packageInfo;
};

// Scans direct subdirectories of pluginsRootDir (sorted deterministically) and loads each valid plugin.
size_t DiscoverAndLoadAll(const std::filesystem::path& pluginsRootDir);

// Applies staged package, reads plugin.json, validates entry path, and loads a single plugin directory.
[[nodiscard]] LoadResult LoadPluginFromDir(const std::filesystem::path& rootDir);

// Direct loader for explicit DLL paths (primarily used by integration tests).
[[nodiscard]] LoadResult LoadFromPath(
    const std::filesystem::path& dllPath,
    const std::filesystem::path& rootDir,
    std::string_view fallbackPluginId = {}
);

[[nodiscard]] std::vector<LoadedPluginInfo> GetLoadedPlugins();
[[nodiscard]] std::optional<LoadedPluginInfo> GetPlugin(std::string_view pluginId);
[[nodiscard]] bool HasLoadedPlugins();

[[nodiscard]] PluginUpdater::StatusSnapshot GetUpdaterStatus(std::string_view pluginId);
bool CheckForPluginUpdate(std::string_view pluginId, bool manual);

// Dispatches a named host lifecycle event (e.g. GKM_PLUGIN_EVENT_ADV_PLAY) to all subscribers.
void EmitEvent(std::string_view eventName, void* payload = nullptr);

void Shutdown(bool isProcessTerminate = false);

// Resets manager state without calling FreeLibrary (used by standalone integration tests).
void ResetForTest();

} // namespace PluginManager
