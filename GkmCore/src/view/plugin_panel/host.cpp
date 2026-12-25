/**
 * @file host.cpp
 * @brief Native Direct2D overlay host for the standalone generic multi-plugin HUD panel (Ctrl+F11).
 *
 * Key Mechanisms:
 * - Pure C ABI v1 Consumer: Reads tabs, setting definitions, values, declarative status rows,
 *   and actions strictly through PluginManager without linking against or special-casing any plugin.
 * - Multi-Plugin Selection: Tracks the active plugin ID and seamlessly reloads state/polling when
 *   the user switches between loaded plugins.
 * - Scoped Status Polling: Polls status rows & host updater state every 200ms only while visible.
 */

#include "view/plugin_panel/host.hpp"

#include "core/hook_engine.hpp"
#include "core/hook_registry.hpp"
#include "core/plugin/plugin_manager.hpp"
#include "core/util/lang.hpp"
#include "core/util/log.hpp"
#include "core/util/platform.hpp"
#include "view/common/overlay_runtime.hpp"
#include "view/common/overlay_window.hpp"
#include "view/dialog/notify_dialog.hpp"
#include "view/plugin_panel/types.hpp"
#include "view/plugin_panel/view.hpp"
#include "view/toast/toast_overlay.hpp"

#include <shellapi.h>
#include <windows.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace PluginPanelHost {
namespace {

constexpr bool kLog = true;
constexpr ULONGLONG kToggleDebounceMs = 200;
constexpr UINT_PTR kStatusTimerId = 0x504C5547; // 'PLUG'
constexpr UINT kStatusPollIntervalMs = 200;
constexpr uint32_t kStringBufCapacity = 2048u + 1u;

std::atomic<ULONGLONG> lastToggleTick{0};
std::mutex activePluginMutex;
std::string activePluginId;

// UI-thread-only overlay window, view, and status tracking.
std::unique_ptr<D2dUI::DCompHudWindow> panelWindow;
std::unique_ptr<PluginPanelUI::PluginPanelView> panelView;
PluginPanelUI::PluginStatus lastPolledStatus{};
bool lifecycleHooksRegistered = false;
bool statusTimerRunning = false;

std::string GetActivePluginId() {
    std::scoped_lock lock(activePluginMutex);
    return activePluginId;
}

void SetActivePluginId(std::string id) {
    std::scoped_lock lock(activePluginMutex);
    activePluginId = std::move(id);
}

std::optional<PluginManager::LoadedPluginInfo> ResolveActivePlugin(
    std::vector<PluginManager::LoadedPluginInfo>* outAll = nullptr
) {
    auto all = PluginManager::GetLoadedPlugins();
    if (all.empty()) {
        if (outAll) outAll->clear();
        return std::nullopt;
    }

    const std::string currentId = GetActivePluginId();
    std::optional<PluginManager::LoadedPluginInfo> chosen;
    if (!currentId.empty()) {
        for (const auto& p : all) {
            if (p.id == currentId) {
                chosen = p;
                break;
            }
        }
    }
    if (!chosen) {
        chosen = all.front();
        SetActivePluginId(chosen->id);
    }

    if (outAll) {
        *outAll = std::move(all);
    }
    return chosen;
}

PluginPanelUI::PluginStatus ReadStatusFromPlugin(const PluginManager::LoadedPluginInfo& plugin) {
    PluginPanelUI::PluginStatus out{};
    const GkmPluginApi* api = plugin.api;
    if (api) {
        if (api->getState) {
            out.state = api->getState();
        }
        if (api->getStatusRowCount && api->getStatusRow) {
            const uint32_t rowCount = api->getStatusRowCount();
            out.rows.reserve(rowCount);
            for (uint32_t i = 0; i < rowCount; ++i) {
                GkmPluginStatusRow raw{};
                raw.structSize = sizeof(raw);
                if (api->getStatusRow(i, &raw) != GKM_PLUGIN_OK) continue;
                PluginPanelUI::PluginStatusRowItem item{};
                item.tabIndex = raw.tabIndex;
                item.id = raw.id;
                item.labelZh = utf8_to_wstr(raw.labelZh);
                item.labelEn = utf8_to_wstr(raw.labelEn);
                item.valueZh = utf8_to_wstr(raw.valueZh);
                item.valueEn = utf8_to_wstr(raw.valueEn);
                item.badgeZh = utf8_to_wstr(raw.badgeZh);
                item.badgeEn = utf8_to_wstr(raw.badgeEn);
                item.actionLabelZh = utf8_to_wstr(raw.actionLabelZh);
                item.actionLabelEn = utf8_to_wstr(raw.actionLabelEn);
                item.actionBusy = (raw.actionBusy != 0);
                item.showProgress = (raw.showProgress != 0);
                item.progressTextZh = utf8_to_wstr(raw.progressTextZh);
                item.progressTextEn = utf8_to_wstr(raw.progressTextEn);
                item.progress = raw.progress;
                out.rows.push_back(std::move(item));
            }
        }
    }

    const PluginUpdater::StatusSnapshot upd = PluginManager::GetUpdaterStatus(plugin.id);
    out.pluginVersion = utf8_to_wstr(upd.currentVersion);
    out.stagedPluginVersion = utf8_to_wstr(upd.stagedVersion);
    out.pluginUpdateConfigured = upd.configured;
    out.pluginChecking = upd.checking;
    out.pluginDownloading = upd.downloading;
    out.pluginUpdatePending = upd.updatePending;
    out.pluginAbiIncompatible = upd.abiIncompatible;
    out.pluginRemoteDisabled = upd.remoteDisabled;
    out.pluginRemoteDeprecated = (upd.remoteStatus == PluginUpdater::RemoteStatus::Deprecated);
    out.pluginDownloadProgress = upd.progress;
    return out;
}

PluginPanelUI::PluginAboutInfo ReadAboutFromPlugin(const PluginManager::LoadedPluginInfo& plugin) {
    PluginPanelUI::PluginAboutInfo out{};
    out.id = utf8_to_wstr(plugin.id);
    out.nameZh = out.id;
    out.nameEn = out.id;
    if (!plugin.logPath.empty()) {
        out.logFilename = plugin.logPath.filename().wstring();
    }

    if (plugin.packageInfo) {
        const auto& pkg = *plugin.packageInfo;
        if (!pkg.name.empty()) out.nameZh = utf8_to_wstr(pkg.name);
        if (!pkg.nameEn.empty()) out.nameEn = utf8_to_wstr(pkg.nameEn);
        if (!pkg.version.empty()) out.version = utf8_to_wstr(pkg.version);
        if (!pkg.description.empty()) out.descriptionZh = utf8_to_wstr(pkg.description);
        if (!pkg.descriptionEn.empty()) out.descriptionEn = utf8_to_wstr(pkg.descriptionEn);
        if (!pkg.license.empty()) out.license = utf8_to_wstr(pkg.license);
        if (!pkg.upstream.empty()) out.upstream = utf8_to_wstr(pkg.upstream);
        if (!pkg.dataSource.empty()) out.dataSource = utf8_to_wstr(pkg.dataSource);
        if (PluginUpdater::IsUsableManifestUrl(pkg.homepage)) {
            out.homepageUrl = utf8_to_wstr(pkg.homepage);
        }
    }
    return out;
}

PluginPanelUI::PluginPanelState ReadStateFromPlugin(
    const PluginManager::LoadedPluginInfo& plugin,
    const std::vector<PluginManager::LoadedPluginInfo>& allPlugins
) {
    PluginPanelUI::PluginPanelState st{};
    st.pluginId = plugin.id;
    st.theme = D2dUI::OverlayRuntime::GetAccentTheme();
    st.locale = Lang::IsChinese() ? PluginPanelUI::Locale::Zh : PluginPanelUI::Locale::En;
    st.supportsReload = (plugin.api && plugin.api->reload != nullptr);

    st.plugins.reserve(allPlugins.size());
    for (const auto& item : allPlugins) {
        PluginPanelUI::PluginChoice choice{};
        choice.id = item.id;
        choice.labelZh = utf8_to_wstr(item.id);
        choice.labelEn = choice.labelZh;
        if (item.packageInfo) {
            if (!item.packageInfo->name.empty()) choice.labelZh = utf8_to_wstr(item.packageInfo->name);
            if (!item.packageInfo->nameEn.empty()) choice.labelEn = utf8_to_wstr(item.packageInfo->nameEn);
        }
        st.plugins.push_back(std::move(choice));
    }

    const GkmPluginApi* api = plugin.api;
    if (!api) return st;

    if (api->getTabCount && api->getTabDef) {
        const uint32_t tabCount = api->getTabCount();
        st.tabs.reserve(tabCount);
        for (uint32_t i = 0; i < tabCount; ++i) {
            GkmPluginTabDef tab{};
            tab.structSize = sizeof(tab);
            if (api->getTabDef(i, &tab) != GKM_PLUGIN_OK) continue;
            PluginPanelUI::PluginTabDef dst{};
            dst.id = tab.id ? tab.id : "";
            dst.labelZh = tab.labelZh ? utf8_to_wstr(tab.labelZh) : utf8_to_wstr(dst.id);
            dst.labelEn = tab.labelEn ? utf8_to_wstr(tab.labelEn) : dst.labelZh;
            dst.showHostUpdate = (tab.flags & GKM_PLUGIN_TAB_FLAG_SHOW_HOST_UPDATE) != 0u;
            st.tabs.push_back(std::move(dst));
        }
    }

    if (api->getSettingCount && api->getSettingDef) {
        const uint32_t count = api->getSettingCount();
        st.settings.reserve(count);
        std::string strBuf(kStringBufCapacity, '\0');

        for (uint32_t i = 0; i < count; ++i) {
            GkmPluginSettingDef def{};
            def.structSize = sizeof(def);
            if (api->getSettingDef(i, &def) != GKM_PLUGIN_OK || !def.id || !*def.id) continue;

            PluginPanelUI::PluginSettingDef dst{};
            dst.id = def.id;
            dst.type = def.type;
            dst.requiresRestart = (def.flags & GKM_PLUGIN_SETTING_FLAG_REQUIRES_RESTART) != 0;
            dst.tabIndex = def.tabIndex;
            dst.dependsOn = def.dependsOn ? def.dependsOn : "";
            dst.defaultBool = (def.defaultValue.boolValue != 0);
            dst.defaultInt = def.defaultValue.intValue;
            dst.defaultFloat = def.defaultValue.floatValue;
            dst.minValue = def.minValue;
            dst.maxValue = def.maxValue;
            dst.step = def.step > 0.0f ? def.step : 1.0f;
            if (def.options && def.optionCount > 0u) {
                dst.options.reserve(def.optionCount);
                for (uint32_t o = 0; o < def.optionCount; ++o) {
                    const auto& srcOpt = def.options[o];
                    PluginPanelUI::PluginSelectOption opt{};
                    opt.value = srcOpt.value;
                    opt.labelZh = srcOpt.labelZh ? utf8_to_wstr(srcOpt.labelZh) : std::to_wstring(srcOpt.value);
                    opt.labelEn = srcOpt.labelEn ? utf8_to_wstr(srcOpt.labelEn) : opt.labelZh;
                    dst.options.push_back(std::move(opt));
                }
            }
            dst.defaultString = def.defaultString ? utf8_to_wstr(def.defaultString) : L"";
            dst.titleZh = def.titleZh ? utf8_to_wstr(def.titleZh) : utf8_to_wstr(def.id);
            dst.titleEn = def.titleEn ? utf8_to_wstr(def.titleEn) : dst.titleZh;
            dst.descZh = def.descZh ? utf8_to_wstr(def.descZh) : L"";
            dst.descEn = def.descEn ? utf8_to_wstr(def.descEn) : dst.descZh;
            dst.placeholderZh = def.placeholderZh ? utf8_to_wstr(def.placeholderZh) : L"";
            dst.placeholderEn = def.placeholderEn ? utf8_to_wstr(def.placeholderEn) : dst.placeholderZh;

            if (def.type == GKM_PLUGIN_SETTING_BOOLEAN) {
                bool cur = dst.defaultBool;
                if (api->getSettingValue) {
                    GkmPluginValue val{};
                    if (api->getSettingValue(def.id, &val) == GKM_PLUGIN_OK) {
                        cur = (val.boolValue != 0);
                    }
                }
                st.boolValues[dst.id] = cur;
                st.savedBoolValues[dst.id] = cur;
            } else if (def.type == GKM_PLUGIN_SETTING_INTEGER || def.type == GKM_PLUGIN_SETTING_SELECT) {
                int32_t cur = dst.defaultInt;
                if (api->getSettingValue) {
                    GkmPluginValue val{};
                    if (api->getSettingValue(def.id, &val) == GKM_PLUGIN_OK) {
                        cur = val.intValue;
                    }
                }
                st.intValues[dst.id] = cur;
                st.savedIntValues[dst.id] = cur;
            } else if (def.type == GKM_PLUGIN_SETTING_DECIMAL) {
                float cur = dst.defaultFloat;
                if (api->getSettingValue) {
                    GkmPluginValue val{};
                    if (api->getSettingValue(def.id, &val) == GKM_PLUGIN_OK) {
                        cur = val.floatValue;
                    }
                }
                st.floatValues[dst.id] = cur;
                st.savedFloatValues[dst.id] = cur;
            } else if (def.type == GKM_PLUGIN_SETTING_STRING) {
                std::wstring cur = dst.defaultString;
                if (api->getStringSettingValue) {
                    strBuf[0] = '\0';
                    if (api->getStringSettingValue(def.id, strBuf.data(), kStringBufCapacity) == GKM_PLUGIN_OK) {
                        cur = utf8_to_wstr(strBuf.c_str());
                    }
                }
                st.stringValues[dst.id] = cur;
                st.savedStringValues[dst.id] = cur;
            }

            st.settings.push_back(std::move(dst));
        }
    }

    st.status = ReadStatusFromPlugin(plugin);
    st.about = ReadAboutFromPlugin(plugin);
    return st;
}

void StopStatusTimerOnUIThread() {
    if (!statusTimerRunning) return;
    statusTimerRunning = false;
    D2dUI::OverlayRuntime::StopTimer(kStatusTimerId);
}

void StartStatusTimerOnUIThread() {
    if (statusTimerRunning) return;
    statusTimerRunning = true;
    D2dUI::OverlayRuntime::StartTimer(kStatusTimerId, kStatusPollIntervalMs, [] {
        if (!panelWindow || !panelWindow->IsVisible() || !panelView) {
            StopStatusTimerOnUIThread();
            return;
        }
        const auto plugin = ResolveActivePlugin();
        if (!plugin) return;
        const PluginPanelUI::PluginStatus next = ReadStatusFromPlugin(*plugin);
        if (!(next == lastPolledStatus)) {
            lastPolledStatus = next;
            panelView->SetStatus(next);
        }
    });
}

void HidePanelOnUIThread() {
    StopStatusTimerOnUIThread();
    if (panelView) {
        panelView->CommitPendingEdits();
    }
    if (panelWindow) {
        panelWindow->Hide();
    }
}

void SyncHitRectsOnUIThread() {
    if (!panelWindow || !panelView) return;
    std::vector<D2D1_RECT_F> rects;
    panelView->CollectHitRects(rects);
    panelWindow->SetHitRectsDip(rects);
}

void ApplySaveOnMainThread(const PluginPanelUI::PluginSavedValues& values) {
    const auto plugin = ResolveActivePlugin();
    if (!plugin || !plugin->api) return;
    const GkmPluginApi* api = plugin->api;
    if (!api->getSettingCount || !api->getSettingDef || !api->saveSettings) return;

    const uint32_t count = api->getSettingCount();
    bool anyDirty = false;
    bool restartRequired = false;
    std::string strBuf(kStringBufCapacity, '\0');

    for (uint32_t i = 0; i < count; ++i) {
        GkmPluginSettingDef def{};
        def.structSize = sizeof(def);
        if (api->getSettingDef(i, &def) != GKM_PLUGIN_OK || !def.id || !*def.id) continue;
        const bool needsRestart = (def.flags & GKM_PLUGIN_SETTING_FLAG_REQUIRES_RESTART) != 0;

        if (def.type == GKM_PLUGIN_SETTING_BOOLEAN && api->setSettingValue) {
            auto it = values.boolValues.find(def.id);
            if (it == values.boolValues.end()) continue;
            bool hadOld = false;
            bool oldVal = (def.defaultValue.boolValue != 0);
            if (api->getSettingValue) {
                GkmPluginValue cur{};
                if (api->getSettingValue(def.id, &cur) == GKM_PLUGIN_OK) {
                    hadOld = true;
                    oldVal = (cur.boolValue != 0);
                }
            }
            if (!hadOld || oldVal != it->second) {
                GkmPluginValue next{};
                next.type = GKM_PLUGIN_SETTING_BOOLEAN;
                next.boolValue = it->second ? 1 : 0;
                if (api->setSettingValue(def.id, &next) == GKM_PLUGIN_OK) {
                    anyDirty = true;
                    if (needsRestart) restartRequired = true;
                }
            }
        } else if ((def.type == GKM_PLUGIN_SETTING_INTEGER || def.type == GKM_PLUGIN_SETTING_SELECT) && api->setSettingValue) {
            auto it = values.intValues.find(def.id);
            if (it == values.intValues.end()) continue;
            bool hadOld = false;
            int32_t oldVal = def.defaultValue.intValue;
            if (api->getSettingValue) {
                GkmPluginValue cur{};
                if (api->getSettingValue(def.id, &cur) == GKM_PLUGIN_OK) {
                    hadOld = true;
                    oldVal = cur.intValue;
                }
            }
            if (!hadOld || oldVal != it->second) {
                GkmPluginValue next{};
                next.type = def.type;
                next.intValue = it->second;
                if (api->setSettingValue(def.id, &next) == GKM_PLUGIN_OK) {
                    anyDirty = true;
                    if (needsRestart) restartRequired = true;
                }
            }
        } else if (def.type == GKM_PLUGIN_SETTING_DECIMAL && api->setSettingValue) {
            auto it = values.floatValues.find(def.id);
            if (it == values.floatValues.end()) continue;
            bool hadOld = false;
            float oldVal = def.defaultValue.floatValue;
            if (api->getSettingValue) {
                GkmPluginValue cur{};
                if (api->getSettingValue(def.id, &cur) == GKM_PLUGIN_OK) {
                    hadOld = true;
                    oldVal = cur.floatValue;
                }
            }
            if (!hadOld || std::abs(oldVal - it->second) > 0.0005f) {
                GkmPluginValue next{};
                next.type = GKM_PLUGIN_SETTING_DECIMAL;
                next.floatValue = it->second;
                if (api->setSettingValue(def.id, &next) == GKM_PLUGIN_OK) {
                    anyDirty = true;
                    if (needsRestart) restartRequired = true;
                }
            }
        } else if (def.type == GKM_PLUGIN_SETTING_STRING && api->setStringSettingValue) {
            auto it = values.stringValues.find(def.id);
            if (it == values.stringValues.end()) continue;
            const std::string nextUtf8 = wstr_to_utf8(it->second);
            bool hadOld = false;
            std::string oldUtf8 = def.defaultString ? def.defaultString : "";
            if (api->getStringSettingValue) {
                strBuf[0] = '\0';
                if (api->getStringSettingValue(def.id, strBuf.data(), kStringBufCapacity) == GKM_PLUGIN_OK) {
                    hadOld = true;
                    oldUtf8 = strBuf.c_str();
                }
            }
            if (!hadOld || oldUtf8 != nextUtf8) {
                if (api->setStringSettingValue(def.id, nextUtf8.c_str()) == GKM_PLUGIN_OK) {
                    anyDirty = true;
                    if (needsRestart) restartRequired = true;
                }
            }
        }
    }

    if (anyDirty) {
        (void)api->saveSettings();
        log_write<kLog>(L"[plugin_panel] Plugin settings saved ({})\n", utf8_to_wstr(plugin->id));
    }

    if (restartRequired) {
        const std::wstring_view msg = Lang::IsChinese()
            ? L"插件设置已变更，将在下次启动游戏时生效"
            : L"Plugin settings changed; they will take effect next time you launch the game";
        NotifyDialog::ShowConfirm(
            Lang::Text::NoticeTitleChanged,
            msg,
            {},
            RestartGame,
            Lang::Text::RestartNow,
            Lang::Text::Ok);
    }
}

void ResetAllOnMainThread() {
    std::vector<PluginManager::LoadedPluginInfo> allPlugins;
    const auto plugin = ResolveActivePlugin(&allPlugins);
    if (!plugin || !plugin->api) return;
    const GkmPluginApi* api = plugin->api;
    if (!api->getSettingCount || !api->getSettingDef || !api->saveSettings) return;

    const uint32_t count = api->getSettingCount();
    bool anyWritten = false;
    bool restartRequired = false;
    std::string strBuf(kStringBufCapacity, '\0');

    for (uint32_t i = 0; i < count; ++i) {
        GkmPluginSettingDef def{};
        def.structSize = sizeof(def);
        if (api->getSettingDef(i, &def) != GKM_PLUGIN_OK || !def.id || !*def.id) continue;
        const bool needsRestart = (def.flags & GKM_PLUGIN_SETTING_FLAG_REQUIRES_RESTART) != 0;

        if ((def.type == GKM_PLUGIN_SETTING_BOOLEAN ||
             def.type == GKM_PLUGIN_SETTING_INTEGER ||
             def.type == GKM_PLUGIN_SETTING_DECIMAL ||
             def.type == GKM_PLUGIN_SETTING_SELECT) && api->setSettingValue) {
            bool changed = true;
            if (api->getSettingValue) {
                GkmPluginValue cur{};
                if (api->getSettingValue(def.id, &cur) == GKM_PLUGIN_OK) {
                    if (def.type == GKM_PLUGIN_SETTING_BOOLEAN) {
                        changed = ((cur.boolValue != 0) != (def.defaultValue.boolValue != 0));
                    } else if (def.type == GKM_PLUGIN_SETTING_DECIMAL) {
                        changed = (std::abs(cur.floatValue - def.defaultValue.floatValue) > 0.0005f);
                    } else {
                        changed = (cur.intValue != def.defaultValue.intValue);
                    }
                }
            }
            if (api->setSettingValue(def.id, &def.defaultValue) == GKM_PLUGIN_OK) {
                anyWritten = true;
                if (changed && needsRestart) restartRequired = true;
            }
        } else if (def.type == GKM_PLUGIN_SETTING_STRING && api->setStringSettingValue) {
            const char* defaultStr = def.defaultString ? def.defaultString : "";
            bool changed = true;
            if (api->getStringSettingValue) {
                strBuf[0] = '\0';
                if (api->getStringSettingValue(def.id, strBuf.data(), kStringBufCapacity) == GKM_PLUGIN_OK) {
                    changed = (std::string_view(strBuf.c_str()) != defaultStr);
                }
            }
            if (api->setStringSettingValue(def.id, defaultStr) == GKM_PLUGIN_OK) {
                anyWritten = true;
                if (changed && needsRestart) restartRequired = true;
            }
        }
    }
    if (anyWritten) {
        (void)api->saveSettings();
    }

    auto nextState = ReadStateFromPlugin(*plugin, allPlugins);
    D2dUI::OverlayRuntime::PostTask([nextState = std::move(nextState)]() mutable {
        if (!panelView) return;
        lastPolledStatus = nextState.status;
        panelView->SetState(nextState);
    });

    if (restartRequired) {
        const std::wstring_view msg = Lang::IsChinese()
            ? L"插件设置已重置，将在下次启动游戏时生效"
            : L"Plugin settings reset; they will take effect next time you launch the game";
        NotifyDialog::ShowConfirm(
            Lang::Text::NoticeTitleChanged,
            msg,
            {},
            RestartGame,
            Lang::Text::RestartNow,
            Lang::Text::Ok);
    }
}

PluginPanelUI::PluginPanelCallbacks MakeCallbacks() {
    PluginPanelUI::PluginPanelCallbacks cb{};
    cb.onSelectPlugin = [](const std::string& pluginId) {
        SetActivePluginId(pluginId);
        D2dUI::OverlayRuntime::PostMainThreadTask([] {
            std::vector<PluginManager::LoadedPluginInfo> allPlugins;
            const auto plugin = ResolveActivePlugin(&allPlugins);
            if (!plugin) return;
            auto nextState = ReadStateFromPlugin(*plugin, allPlugins);
            D2dUI::OverlayRuntime::PostTask([nextState = std::move(nextState)]() mutable {
                if (!panelView) return;
                lastPolledStatus = nextState.status;
                panelView->SetState(nextState);
            });
        });
    };
    cb.onSave = [](const PluginPanelUI::PluginSavedValues& values) {
        D2dUI::OverlayRuntime::PostMainThreadTask([values] {
            ApplySaveOnMainThread(values);
        });
    };
    cb.onResetAll = [] {
        D2dUI::OverlayRuntime::PostMainThreadTask([] {
            ResetAllOnMainThread();
        });
    };
    cb.onReload = [] {
        D2dUI::OverlayRuntime::PostMainThreadTask([] {
            const auto plugin = ResolveActivePlugin();
            if (!plugin || !plugin->api || !plugin->api->reload) return;
            (void)plugin->api->reload();
            const PluginPanelUI::PluginStatus next = ReadStatusFromPlugin(*plugin);
            D2dUI::OverlayRuntime::PostTask([next] {
                if (!panelView) return;
                lastPolledStatus = next;
                panelView->SetStatus(next);
            });
        });
    };
    cb.onInvokeAction = [](const std::string& actionId) {
        D2dUI::OverlayRuntime::PostMainThreadTask([actionId] {
            const auto plugin = ResolveActivePlugin();
            if (!plugin || !plugin->api || !plugin->api->invokeAction) return;
            (void)plugin->api->invokeAction(actionId.c_str());
            const PluginPanelUI::PluginStatus next = ReadStatusFromPlugin(*plugin);
            D2dUI::OverlayRuntime::PostTask([next] {
                if (!panelView) return;
                lastPolledStatus = next;
                panelView->SetStatus(next);
            });
        });
    };
    cb.onCheckPluginUpdate = [] {
        D2dUI::OverlayRuntime::PostMainThreadTask([] {
            const auto plugin = ResolveActivePlugin();
            if (!plugin) return;
            (void)PluginManager::CheckForPluginUpdate(plugin->id, true);
        });
    };
    cb.onOpenDir = [] {
        const auto plugin = ResolveActivePlugin();
        if (plugin && !plugin->rootDir.empty()) {
            ShellExecuteW(nullptr, L"open", plugin->rootDir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
    };
    cb.onOpenLog = [] {
        const auto plugin = ResolveActivePlugin();
        if (!plugin) return;
        const std::filesystem::path target = (!plugin->logPath.empty() && std::filesystem::exists(plugin->logPath))
            ? plugin->logPath
            : plugin->rootDir;
        if (!target.empty()) {
            ShellExecuteW(nullptr, L"open", target.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
    };
    cb.onOpenHomepage = [] {
        const auto plugin = ResolveActivePlugin();
        if (plugin && plugin->packageInfo && PluginUpdater::IsUsableManifestUrl(plugin->packageInfo->homepage)) {
            const std::wstring url = utf8_to_wstr(plugin->packageInfo->homepage);
            ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
    };
    cb.onClose = [] {
        HidePanelOnUIThread();
    };
    cb.onDragStart = [] {
        if (panelWindow) panelWindow->StartDrag();
    };
    cb.onInputFocus = [](bool active) {
        if (panelWindow) panelWindow->SetTemporaryActivatable(active);
    };
    return cb;
}

void EnsureWindowCreatedOnUIThread(const PluginPanelUI::PluginPanelState& initialState) {
    if (!lifecycleHooksRegistered) {
        lifecycleHooksRegistered = true;
        D2dUI::OverlayRuntime::AddUIShutdownHook([] {
            StopStatusTimerOnUIThread();
            if (panelWindow) {
                D2dUI::OverlayRuntime::UntrackWindow(panelWindow.get());
                panelView.reset();
                panelWindow->Destroy();
                panelWindow.reset();
            } else {
                panelView.reset();
            }
        });
        D2dUI::OverlayRuntime::AddProcessTerminateHook([] {
            statusTimerRunning = false;
            panelView.release();
            panelWindow.release();
        });
        D2dUI::OverlayRuntime::SubscribeThemeChanged([](D2dUI::AccentTheme theme) {
            D2dUI::OverlayRuntime::PostTask([theme] {
                if (panelView) panelView->SetTheme(theme);
            });
        });
    }

    if (panelWindow && panelView) return;

    HWND gameHwnd = GetHWnd();
    if (!gameHwnd || !IsWindow(gameHwnd)) {
        log_write<kLog>(L"[plugin_panel] Game HWND unavailable\n");
        return;
    }

    panelWindow = std::make_unique<D2dUI::DCompHudWindow>();
    if (!panelWindow->Create(
            gameHwnd,
            L"GkmD2dPluginPanelOverlay",
            L"GkmHook Plugin Panel",
            static_cast<int>(PluginPanelUI::PluginPanelView::kCanvasWidth),
            static_cast<int>(PluginPanelUI::PluginPanelView::kCanvasHeight),
            0,
            true)) {
        log_write<kLog>(L"[plugin_panel] Failed to create Plugin Panel D2D window\n");
        panelWindow.reset();
        return;
    }

    panelWindow->SetAnchor(D2dUI::AnchorMode::Center, 0, 0);
    D2dUI::OverlayRuntime::TrackWindow(panelWindow.get());

    panelView = std::make_unique<PluginPanelUI::PluginPanelView>(panelWindow->Factory(), panelWindow->DWrite());
    panelView->SetCallbacks(MakeCallbacks());
    panelView->SetRequestRenderCallback([] {
        if (panelWindow) panelWindow->RequestRender();
    });
    panelView->SetLayoutChangedCallback([] {
        SyncHitRectsOnUIThread();
    });
    panelView->SetState(initialState);
    lastPolledStatus = initialState.status;

    panelWindow->SetRenderCallback([](ID2D1DeviceContext* dc, D2D1_SIZE_F sizeDip) {
        return panelView ? panelView->Render(dc, sizeDip) : false;
    });
    panelWindow->SetInputCallback([](HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, D2D1_POINT_2F ptDip) {
        return panelView ? panelView->HandleInput(hwnd, msg, wParam, lParam, ptDip) : false;
    });
    panelWindow->SetCursorCallback([](D2D1_POINT_2F ptDip) {
        return panelView ? panelView->QueryCursor(ptDip) : nullptr;
    });
    panelWindow->SetDeactivatedCallback([] {
        if (panelView) panelView->OnWindowDeactivated();
    });
    panelWindow->SetClosedCallback([] {
        StopStatusTimerOnUIThread();
    });

    SyncHitRectsOnUIThread();
}

AutoInit _initPluginPanelHost{[] {
    HookEngine::KeyDown.subscribe([](const KeyEvent& e) {
        if (e.isRepeat) return;
        if (e.key == VK_F11 && e.ctrl && !e.shift && !e.alt) {
            Toggle();
        }
    });
}};

} // namespace

void Initialize() {
    if (!D2dUI::OverlayRuntime::EnsureStarted()) return;
    std::vector<PluginManager::LoadedPluginInfo> allPlugins;
    const auto plugin = ResolveActivePlugin(&allPlugins);
    if (!plugin) return;
    auto state = ReadStateFromPlugin(*plugin, allPlugins);
    D2dUI::OverlayRuntime::PostTask([state = std::move(state)]() mutable {
        EnsureWindowCreatedOnUIThread(state);
    });
}

void Toggle() {
    const ULONGLONG now = GetTickCount64();
    const ULONGLONG prev = lastToggleTick.load(std::memory_order_relaxed);
    if (now - prev < kToggleDebounceMs) return;
    lastToggleTick.store(now, std::memory_order_relaxed);

    std::vector<PluginManager::LoadedPluginInfo> allPlugins;
    const auto plugin = ResolveActivePlugin(&allPlugins);
    if (!plugin) {
        const auto locale = Lang::IsChinese() ? PluginPanelUI::Locale::Zh : PluginPanelUI::Locale::En;
        GlobalToast::Show(PluginPanelUI::GetStrings(locale).pluginNotLoadedToast, GlobalToast::Tone::Warning, 1800u);
        return;
    }

    if (!D2dUI::OverlayRuntime::EnsureStarted()) return;
    auto state = ReadStateFromPlugin(*plugin, allPlugins);

    D2dUI::OverlayRuntime::PostTask([state = std::move(state)]() mutable {
        EnsureWindowCreatedOnUIThread(state);
        if (!panelWindow || !panelView) return;

        if (panelWindow->IsVisible()) {
            HidePanelOnUIThread();
            return;
        }

        lastPolledStatus = state.status;
        panelView->SetState(state);
        panelWindow->Show();
        StartStatusTimerOnUIThread();
    });
}

} // namespace PluginPanelHost
