/**
 * @file plugin_manager.cpp
 * @brief Multi-plugin discovery, dynamic loader, per-plugin isolated logging, and C ABI v1 event bus.
 *
 * Key Mechanisms:
 * - Directory Discovery: Scans <CONFIG_DIR>/plugins/<subdir>/ during Hooks::InstallDeferred via AutoInit,
 *   applying staged .zip packages locally before reading plugin.json and loading each DLL so all plugin
 *   hooks share GkmCore's unified MinHook queue and duplicate-target tracking.
 * - Per-Plugin Context Isolation: Each PluginInstance owns its own GkmPluginHost context pointer,
 *   init-window hook guard, and dedicated <rootDir>/<id>.log file handle.
 * - Safe Lifetime: Never calls FreeLibrary at exit, and enforces mutually exclusive confirm/dismiss
 *   callback settlement so plugin-allocated userData cannot leak or double-fire.
 */

#include "core/plugin/plugin_manager.hpp"

#include "core/hook_engine.hpp"
#include "core/hook_registry.hpp"
#include "core/util/data_dir.hpp"
#include "core/util/lang.hpp"
#include "core/util/log.hpp"
#include "core/util/platform.hpp"
#include "state/lifecycle_state.hpp"
#include "view/dialog/notify_dialog.hpp"
#include "view/toast/toast_overlay.hpp"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace PluginManager {
namespace {

// ==================== Constants & Types ====================

constexpr bool kLog = true;
constexpr wchar_t kPluginsDirName[] = L"plugins";
constexpr char kGetApiExportName[] = "GkmPluginGetApi";
constexpr uint32_t kDefaultToastDurationMs = 1600u;

struct ConfirmCallbackState {
    GkmPluginCallback onConfirm = nullptr;
    GkmPluginCallback onDismiss = nullptr;
    void* userData = nullptr;
    std::atomic<bool> invoked{false};

    void InvokeConfirm() {
        if (invoked.exchange(true, std::memory_order_acq_rel)) return;
        if (onConfirm) onConfirm(userData);
    }

    void InvokeDismiss() {
        if (invoked.exchange(true, std::memory_order_acq_rel)) return;
        if (onDismiss) onDismiss(userData);
    }

    ~ConfirmCallbackState() {
        InvokeDismiss();
    }
};

struct AcceptHooksScope {
    std::atomic<bool>& flag;
    explicit AcceptHooksScope(std::atomic<bool>& target) : flag(target) {
        flag.store(true, std::memory_order_release);
    }
    ~AcceptHooksScope() {
        flag.store(false, std::memory_order_release);
    }
    AcceptHooksScope(const AcceptHooksScope&) = delete;
    AcceptHooksScope& operator=(const AcceptHooksScope&) = delete;
};

struct EventSubscription {
    std::string pluginId;
    GkmPluginEventCallback callback = nullptr;
    void* userData = nullptr;
};

struct PluginInstance {
    std::string id;
    std::filesystem::path rootDir;
    std::filesystem::path logPath;
    std::mutex logMutex;
    void* logFile = nullptr;
    std::atomic<bool> acceptingHooks{false};
    GkmPluginHost host{};
    const GkmPluginApi* api = nullptr;
    std::atomic<bool> active{false};
};

// ==================== Internal State ====================

std::mutex managerMutex;
std::vector<std::unique_ptr<PluginInstance>> instances;

std::mutex eventMutex;
std::unordered_map<std::string, std::vector<EventSubscription>> eventSubscribers;

// ==================== Implementation & Slices ====================

// -------------------- Helpers --------------------

std::wstring SanitizeLogBaseName(std::string_view pluginId) {
    std::string clean;
    clean.reserve(pluginId.size());
    for (unsigned char ch : pluginId) {
        if (std::isalnum(ch) || ch == '-' || ch == '_' || ch == '.') {
            clean.push_back(static_cast<char>(ch));
        } else {
            clean.push_back('_');
        }
    }
    if (clean.empty()) clean = "plugin";
    return utf8_to_wstr(clean) + L".log";
}

bool ResolveSafeEntryPath(
    const std::filesystem::path& rootDir,
    std::string_view entryUtf8,
    std::filesystem::path& outPath
) {
    if (entryUtf8.empty()) return false;
    const std::filesystem::path rel = std::filesystem::path(utf8_to_wstr(entryUtf8));
    if (rel.empty() || rel.is_absolute() || rel.has_root_name() || rel.has_root_directory()) {
        return false;
    }
    for (const auto& part : rel) {
        if (part == L".." || part == L".") {
            if (part == L"..") return false;
        }
    }
    const std::filesystem::path normalizedRoot = rootDir.lexically_normal();
    const std::filesystem::path candidate = (normalizedRoot / rel).lexically_normal();
    const std::filesystem::path relativeBack = candidate.lexically_relative(normalizedRoot);
    if (relativeBack.empty() || relativeBack.is_absolute()) return false;
    for (const auto& part : relativeBack) {
        if (part == L"..") return false;
    }
    outPath = candidate;
    return true;
}

// -------------------- Per-Plugin Dedicated Log --------------------

void CloseInstanceLog(PluginInstance& inst) {
    std::scoped_lock lock(inst.logMutex);
    if (inst.logFile) {
        FlushFileBuffers(inst.logFile);
        CloseHandle(inst.logFile);
        inst.logFile = nullptr;
    }
}

void OpenInstanceLog(PluginInstance& inst) {
    const std::wstring filename = SanitizeLogBaseName(inst.id);
    inst.logPath = inst.rootDir / filename;
    if (!kLogEnabled || !log_file_enabled()) return;

    std::scoped_lock lock(inst.logMutex);
    if (inst.logFile) {
        FlushFileBuffers(inst.logFile);
        CloseHandle(inst.logFile);
        inst.logFile = nullptr;
    }

    std::error_code ec;
    std::filesystem::create_directories(inst.rootDir, ec);
    RotateExistingLog(inst.rootDir, kMaxRotatedLogs, filename.c_str());
    HANDLE handle = CreateFileW(
        inst.logPath.c_str(), GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
        CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr
    );
    if (handle != INVALID_HANDLE_VALUE) {
        inst.logFile = handle;
    }
}

// -------------------- Host ABI Callbacks --------------------

void HostLog(void* context, int32_t level, const char* message) {
    if (!message) return;
    auto* inst = static_cast<PluginInstance*>(context);
    const char* tag = "INFO";
    switch (level) {
    case GKM_PLUGIN_LOG_DEBUG:
        tag = "DEBUG";
        break;
    case GKM_PLUGIN_LOG_WARN:
        tag = "WARN";
        break;
    case GKM_PLUGIN_LOG_ERROR:
        tag = "ERROR";
        break;
    default:
        break;
    }

    if constexpr (kLog && kLogEnabled) {
        const std::string line = std::format("[{}] {}", tag, message);
        if constexpr (kDbgEnabled) {
            const std::string pluginTag = inst ? inst->id : "plugin";
            const std::string dbgLine = std::format("[{}]{}\n", pluginTag, line);
            OutputDebugStringW(utf8_to_wstr(dbgLine).c_str());
        }
        if (inst) {
            std::scoped_lock lock(inst->logMutex);
            WriteTimestampedLine(inst->logFile, line);
        }
    }
}

int32_t HostRegisterHook(void* context, const char* name, void* target, void* detour, void** originalOut) {
    auto* inst = static_cast<PluginInstance*>(context);
    if (!inst || !inst->acceptingHooks.load(std::memory_order_acquire)) {
        log_write<kLog>(
            "[plugin:{}] registerHook rejected outside init window: {}\n",
            inst ? inst->id : "unknown",
            name ? name : "(null)"
        );
        return GKM_PLUGIN_UNSUPPORTED;
    }
    if (!target || !detour || !originalOut) {
        return GKM_PLUGIN_INVALID_ARGUMENT;
    }

    const InitResult result = Hooks::detail::QueueManualHookRaw(target, detour, originalOut, name);
    if (result) return GKM_PLUGIN_OK;
    if (result.error().starts_with("Duplicate")) return GKM_PLUGIN_DUPLICATE;
    log_write<kLog>("[plugin:{}] registerHook failed: {}\n", inst->id, result.error());
    return GKM_PLUGIN_FAILED;
}

int32_t HostSubscribeEvent(void* context, const char* eventName, GkmPluginEventCallback callback, void* userData) {
    auto* inst = static_cast<PluginInstance*>(context);
    if (!inst || !eventName || !*eventName || !callback) {
        return GKM_PLUGIN_INVALID_ARGUMENT;
    }
    if (!inst->acceptingHooks.load(std::memory_order_acquire)) {
        log_write<kLog>(
            "[plugin:{}] subscribeEvent rejected outside init window: {}\n",
            inst->id, eventName
        );
        return GKM_PLUGIN_UNSUPPORTED;
    }

    std::scoped_lock lock(eventMutex);
    auto& list = eventSubscribers[std::string(eventName)];
    list.push_back(EventSubscription{
        .pluginId = inst->id,
        .callback = callback,
        .userData = userData,
    });
    return GKM_PLUGIN_OK;
}

void RemoveSubscriptionsForPlugin(std::string_view pluginId) {
    std::scoped_lock lock(eventMutex);
    for (auto& [_, list] : eventSubscribers) {
        std::erase_if(list, [&](const EventSubscription& sub) {
            return sub.pluginId == pluginId;
        });
    }
}

void HostNotify(void*, const char* title, const char* message, const char* okText, const char* warning) {
    const std::wstring wideTitle = title ? utf8_to_wstr(title) : L"";
    const std::wstring wideMessage = message ? utf8_to_wstr(message) : L"";
    const std::wstring wideOk = (okText && *okText) ? utf8_to_wstr(okText) : std::wstring(Lang::Text::Ok);
    const std::wstring wideWarning = warning ? utf8_to_wstr(warning) : L"";
    NotifyDialog::ShowNotice(wideTitle, wideMessage, wideOk, wideWarning);
}

void HostToast(void*, const char* tag, const char* message, int32_t tone, uint32_t durationMs) {
    const std::wstring wideMessage = message ? utf8_to_wstr(message) : L"";
    if (wideMessage.empty()) return;

    GlobalToast::Tone mappedTone = GlobalToast::Tone::Neutral;
    if (tone == GKM_PLUGIN_TONE_SUCCESS) {
        mappedTone = GlobalToast::Tone::Success;
    } else if (tone == GKM_PLUGIN_TONE_WARNING) {
        mappedTone = GlobalToast::Tone::Warning;
    }

    const uint32_t effectiveDuration = durationMs > 0 ? durationMs : kDefaultToastDurationMs;
    if (tag && *tag) {
        GlobalToast::ShowWithTag(utf8_to_wstr(tag), wideMessage, mappedTone, effectiveDuration);
    } else {
        GlobalToast::Show(wideMessage, mappedTone, effectiveDuration);
    }
}

void HostConfirm(
    void*, const char* title, const char* message, const char* warning,
    const char* okText, const char* cancelText,
    GkmPluginCallback onConfirm, GkmPluginCallback onDismiss, void* userData
) {
    auto state = std::make_shared<ConfirmCallbackState>();
    state->onConfirm = onConfirm;
    state->onDismiss = onDismiss;
    state->userData = userData;

    const std::wstring wideTitle = title ? utf8_to_wstr(title) : L"";
    const std::wstring wideMessage = message ? utf8_to_wstr(message) : L"";
    const std::wstring wideWarning = warning ? utf8_to_wstr(warning) : L"";
    const std::wstring wideOk = (okText && *okText)
        ? utf8_to_wstr(okText)
        : (Lang::IsChinese() ? L"确定" : L"OK");
    const std::wstring wideCancel = (cancelText && *cancelText)
        ? utf8_to_wstr(cancelText)
        : (Lang::IsChinese() ? L"取消" : L"Cancel");

    NotifyDialog::ShowConfirm(
        wideTitle, wideMessage, wideWarning,
        [state] { state->InvokeConfirm(); },
        wideOk, wideCancel,
        [state] { state->InvokeDismiss(); }
    );
}

GkmPluginHost MakeHostCallbacks(PluginInstance* inst) {
    return GkmPluginHost{
        .abiVersion = GKM_PLUGIN_ABI_VERSION,
        .structSize = sizeof(GkmPluginHost),
        .context = inst,
        .log = HostLog,
        .registerHook = HostRegisterHook,
        .subscribeEvent = HostSubscribeEvent,
        .notify = HostNotify,
        .toast = HostToast,
        .confirm = HostConfirm,
    };
}

LoadedPluginInfo BuildLoadedInfo(const PluginInstance& inst) {
    return LoadedPluginInfo{
        .id = inst.id,
        .rootDir = inst.rootDir,
        .logPath = inst.logPath,
        .api = inst.api,
        .packageInfo = PluginUpdater::ReadLocalPackageInfo(inst.rootDir),
    };
}

LoadResult LoadPluginInternal(
    const std::filesystem::path& dllPath,
    const std::filesystem::path& rootDir,
    std::string_view fallbackPluginId,
    bool alreadyAppliedStaged
) {
    std::scoped_lock lock(managerMutex);

    if (!alreadyAppliedStaged) {
        // Apply any already-downloaded staged package purely from local disk before LoadLibraryExW.
        (void)PluginUpdater::ApplyStagedPackage(rootDir);
    }

    std::string fallbackId = std::string(fallbackPluginId);
    if (fallbackId.empty()) {
        fallbackId = wstr_to_utf8(rootDir.filename().wstring());
    }
    if (fallbackId.empty()) {
        fallbackId = "plugin";
    }

    const std::string pluginId = PluginUpdater::RegisterFromRootDir(
        rootDir, fallbackId, GKM_PLUGIN_ABI_VERSION
    );

    for (const auto& existing : instances) {
        if (existing && existing->active.load(std::memory_order_acquire) && existing->id == pluginId) {
            return LoadResult::AlreadyLoaded;
        }
    }

    if (PluginUpdater::IsPluginRemotelyDisabled(rootDir)) {
        (void)PluginUpdater::CheckForUpdateAsync(pluginId, false);
        log_write<kLog>(L"[plugin] skipped due to remote disable/deprecation: {}\n", rootDir.wstring());
        return LoadResult::RemotelyDisabled;
    }

    std::error_code ec;
    if (!std::filesystem::is_regular_file(dllPath, ec)) {
        (void)PluginUpdater::CheckForUpdateAsync(pluginId, false);
        log_write<kLog>(L"[plugin] DLL not found: {}\n", dllPath.wstring());
        return LoadResult::Missing;
    }

    HMODULE module = LoadLibraryExW(dllPath.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!module) {
        (void)PluginUpdater::CheckForUpdateAsync(pluginId, false);
        log_write<kLog>(
            L"[plugin] LoadLibraryExW failed ({}): {}\n",
            GetLastError(), dllPath.wstring()
        );
        return LoadResult::LoadLibraryFailed;
    }

    // Never call FreeLibrary on failure or shutdown to avoid unloading active detours or CRT state.
    auto getApi = reinterpret_cast<GkmPluginGetApiFn>(GetProcAddress(module, kGetApiExportName));
    if (!getApi) {
        log_write<kLog>("[plugin:{}] missing export {}\n", pluginId, kGetApiExportName);
        return LoadResult::MissingExport;
    }

    const GkmPluginApi* api = getApi(GKM_PLUGIN_ABI_VERSION);
    if (!api) {
        log_write<kLog>("[plugin:{}] {} rejected ABI version {}\n", pluginId, kGetApiExportName, GKM_PLUGIN_ABI_VERSION);
        return LoadResult::AbiMismatch;
    }
    if (api->abiVersion != GKM_PLUGIN_ABI_VERSION) {
        log_write<kLog>(
            "[plugin:{}] ABI version mismatch: got {}, expected {}\n",
            pluginId, api->abiVersion, GKM_PLUGIN_ABI_VERSION
        );
        return LoadResult::AbiMismatch;
    }
    if (api->structSize < sizeof(GkmPluginApi)) {
        log_write<kLog>(
            "[plugin:{}] API struct too small: got {}, expected >= {}\n",
            pluginId, api->structSize, sizeof(GkmPluginApi)
        );
        return LoadResult::StructTooSmall;
    }
    if (!api->init) {
        log_write<kLog>("[plugin:{}] API init pointer is null\n", pluginId);
        return LoadResult::InitFailed;
    }

    auto inst = std::make_unique<PluginInstance>();
    inst->id = pluginId;
    inst->rootDir = rootDir;
    inst->api = api;
    inst->host = MakeHostCallbacks(inst.get());
    OpenInstanceLog(*inst);

    const std::string rootDirUtf8 = wstr_to_utf8(rootDir.wstring());
    int32_t initStatus = GKM_PLUGIN_FAILED;
    {
        AcceptHooksScope guard(inst->acceptingHooks);
        initStatus = api->init(&inst->host, rootDirUtf8.c_str());
    }
    if (initStatus != GKM_PLUGIN_OK) {
        RemoveSubscriptionsForPlugin(inst->id);
        CloseInstanceLog(*inst);
        log_write<kLog>("[plugin:{}] init failed with status {}\n", pluginId, initStatus);
        return LoadResult::InitFailed;
    }

    inst->active.store(true, std::memory_order_release);
    instances.push_back(std::move(inst));
    (void)PluginUpdater::CheckForUpdateAsync(pluginId, false);
    log_write<kLog>(L"[plugin] loaded {} from {}\n", utf8_to_wstr(pluginId), dllPath.wstring());
    return LoadResult::Loaded;
}

// -------------------- Deferred Plugin Bootstrap --------------------

AutoInit _initPluginManager{[] {
    LifecycleState::AdvEnginePlayed.subscribe([](void* advEngine) {
        EmitEvent(GKM_PLUGIN_EVENT_ADV_PLAY, advEngine);
    });
    LifecycleState::AdvEngineStopped.subscribe([](void* advEngine) {
        EmitEvent(GKM_PLUGIN_EVENT_ADV_STOP, advEngine);
    });

    const std::wstring dllDir = DllDir();
    if (dllDir.empty()) return;

    const std::filesystem::path pluginsRoot = std::filesystem::path(dllDir) / CONFIG_DIR / kPluginsDirName;
    (void)DiscoverAndLoadAll(pluginsRoot);
}};

} // namespace

// ==================== Public API ====================

LoadResult LoadPluginFromDir(const std::filesystem::path& rootDir) {
    // Apply staged package before reading plugin.json so updated entry/version take effect immediately.
    (void)PluginUpdater::ApplyStagedPackage(rootDir);

    const auto pkg = PluginUpdater::ReadLocalPackageInfo(rootDir);
    if (!pkg || pkg->entry.empty()) {
        return LoadResult::MissingManifest;
    }

    std::filesystem::path dllPath;
    if (!ResolveSafeEntryPath(rootDir, pkg->entry, dllPath)) {
        log_write<kLog>(
            L"[plugin] rejected unsafe entry '{}' in {}\n",
            utf8_to_wstr(pkg->entry), rootDir.wstring()
        );
        return LoadResult::InvalidEntryPath;
    }

    return LoadPluginInternal(dllPath, rootDir, pkg->id, true);
}

size_t DiscoverAndLoadAll(const std::filesystem::path& pluginsRootDir) {
    std::error_code ec;
    if (!std::filesystem::is_directory(pluginsRootDir, ec)) {
        return 0;
    }

    std::vector<std::filesystem::path> subdirs;
    for (const auto& entry : std::filesystem::directory_iterator(pluginsRootDir, ec)) {
        if (ec) break;
        std::error_code dirEc;
        if (entry.is_directory(dirEc)) {
            subdirs.push_back(entry.path());
        }
    }
    std::sort(subdirs.begin(), subdirs.end());

    size_t loadedCount = 0;
    for (const auto& dir : subdirs) {
        if (LoadPluginFromDir(dir) == LoadResult::Loaded) {
            ++loadedCount;
        }
    }
    return loadedCount;
}

LoadResult LoadFromPath(
    const std::filesystem::path& dllPath,
    const std::filesystem::path& rootDir,
    std::string_view fallbackPluginId
) {
    return LoadPluginInternal(dllPath, rootDir, fallbackPluginId, false);
}

std::vector<LoadedPluginInfo> GetLoadedPlugins() {
    std::scoped_lock lock(managerMutex);
    std::vector<LoadedPluginInfo> out;
    out.reserve(instances.size());
    for (const auto& inst : instances) {
        if (inst && inst->active.load(std::memory_order_acquire) && inst->api) {
            out.push_back(BuildLoadedInfo(*inst));
        }
    }
    return out;
}

std::optional<LoadedPluginInfo> GetPlugin(std::string_view pluginId) {
    std::scoped_lock lock(managerMutex);
    for (const auto& inst : instances) {
        if (inst && inst->active.load(std::memory_order_acquire) && inst->api && inst->id == pluginId) {
            return BuildLoadedInfo(*inst);
        }
    }
    return std::nullopt;
}

bool HasLoadedPlugins() {
    std::scoped_lock lock(managerMutex);
    for (const auto& inst : instances) {
        if (inst && inst->active.load(std::memory_order_acquire) && inst->api) {
            return true;
        }
    }
    return false;
}

PluginUpdater::StatusSnapshot GetUpdaterStatus(std::string_view pluginId) {
    return PluginUpdater::GetStatus(pluginId);
}

bool CheckForPluginUpdate(std::string_view pluginId, bool manual) {
    return PluginUpdater::CheckForUpdateAsync(pluginId, manual);
}

void EmitEvent(std::string_view eventName, void* payload) {
    if (eventName.empty()) return;

    std::vector<EventSubscription> snapshot;
    std::string nameCopy;
    {
        std::scoped_lock lock(eventMutex);
        const auto it = eventSubscribers.find(std::string(eventName));
        if (it == eventSubscribers.end() || it->second.empty()) return;
        snapshot = it->second;
        nameCopy = it->first;
    }

    for (const auto& sub : snapshot) {
        if (sub.callback) {
            sub.callback(nameCopy.c_str(), payload, sub.userData);
        }
    }
}

void Shutdown(bool isProcessTerminate) {
    PluginUpdater::Shutdown(isProcessTerminate);
    // Avoid invoking plugin shutdown() (which takes no terminate flag) or closing logs under Loader Lock.
    if (isProcessTerminate) return;

    {
        std::scoped_lock lock(eventMutex);
        eventSubscribers.clear();
    }

    std::vector<PluginInstance*> toShutdown;
    {
        std::scoped_lock lock(managerMutex);
        toShutdown.reserve(instances.size());
        for (auto it = instances.rbegin(); it != instances.rend(); ++it) {
            if (*it && (*it)->active.exchange(false, std::memory_order_acq_rel)) {
                toShutdown.push_back(it->get());
            }
        }
    }

    for (PluginInstance* inst : toShutdown) {
        if (inst->api && inst->api->shutdown) {
            inst->api->shutdown();
        }
        CloseInstanceLog(*inst);
    }
}

void ResetForTest() {
    {
        std::scoped_lock lock(eventMutex);
        eventSubscribers.clear();
    }
    {
        std::scoped_lock lock(managerMutex);
        for (auto& inst : instances) {
            if (inst) {
                inst->active.store(false, std::memory_order_release);
                inst->acceptingHooks.store(false, std::memory_order_release);
                CloseInstanceLog(*inst);
            }
        }
        instances.clear();
    }
    PluginUpdater::UnregisterAllForTest();
}

} // namespace PluginManager
