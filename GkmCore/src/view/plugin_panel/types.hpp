#pragma once

#include "view/common/utils.hpp"

#include <gkm_plugin/abi.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace PluginPanelUI {

using AccentTheme = D2dUI::AccentTheme;
using Locale = D2dUI::Locale;

struct PluginChoice {
    std::string id;
    std::wstring labelZh;
    std::wstring labelEn;

    [[nodiscard]] const std::wstring& Label(Locale locale) const {
        if (locale == Locale::En) return !labelEn.empty() ? labelEn : labelZh;
        return !labelZh.empty() ? labelZh : labelEn;
    }
};

struct PluginTabDef {
    std::string id;
    std::wstring labelZh;
    std::wstring labelEn;
    bool showHostUpdate = false;

    [[nodiscard]] const std::wstring& Label(Locale locale) const {
        return locale == Locale::En ? labelEn : labelZh;
    }
};

struct PluginSelectOption {
    int32_t value = 0;
    std::wstring labelZh;
    std::wstring labelEn;

    [[nodiscard]] const std::wstring& Label(Locale locale) const {
        return locale == Locale::En ? labelEn : labelZh;
    }
};

struct PluginSettingDef {
    std::string id;
    int32_t type = GKM_PLUGIN_SETTING_BOOLEAN;
    bool requiresRestart = false;
    uint32_t tabIndex = 0u;
    std::string dependsOn;
    bool defaultBool = false;
    int32_t defaultInt = 0;
    float defaultFloat = 0.0f;
    float minValue = 0.0f;
    float maxValue = 1.0f;
    float step = 1.0f;
    std::vector<PluginSelectOption> options;
    std::wstring defaultString;
    std::wstring titleZh;
    std::wstring titleEn;
    std::wstring descZh;
    std::wstring descEn;
    std::wstring placeholderZh;
    std::wstring placeholderEn;

    [[nodiscard]] const std::wstring& Title(Locale locale) const {
        return locale == Locale::En ? titleEn : titleZh;
    }
    [[nodiscard]] const std::wstring& Desc(Locale locale) const {
        return locale == Locale::En ? descEn : descZh;
    }
    [[nodiscard]] const std::wstring& Placeholder(Locale locale) const {
        return locale == Locale::En ? placeholderEn : placeholderZh;
    }
};

struct PluginStatusRowItem {
    uint32_t tabIndex = 0u;
    std::string id;
    std::wstring labelZh;
    std::wstring labelEn;
    std::wstring valueZh;
    std::wstring valueEn;
    std::wstring badgeZh;
    std::wstring badgeEn;
    std::wstring actionLabelZh;
    std::wstring actionLabelEn;
    bool actionBusy = false;
    bool showProgress = false;
    std::wstring progressTextZh;
    std::wstring progressTextEn;
    float progress = -1.0f;

    [[nodiscard]] const std::wstring& Label(Locale locale) const {
        return (locale == Locale::En && !labelEn.empty()) ? labelEn : labelZh;
    }
    [[nodiscard]] const std::wstring& Value(Locale locale) const {
        return (locale == Locale::En && !valueEn.empty()) ? valueEn : valueZh;
    }
    [[nodiscard]] const std::wstring& Badge(Locale locale) const {
        return (locale == Locale::En && !badgeEn.empty()) ? badgeEn : badgeZh;
    }
    [[nodiscard]] const std::wstring& ActionLabel(Locale locale) const {
        return (locale == Locale::En && !actionLabelEn.empty()) ? actionLabelEn : actionLabelZh;
    }
    [[nodiscard]] const std::wstring& ProgressText(Locale locale) const {
        return (locale == Locale::En && !progressTextEn.empty()) ? progressTextEn : progressTextZh;
    }

    bool operator==(const PluginStatusRowItem& other) const {
        return tabIndex == other.tabIndex &&
            id == other.id &&
            labelZh == other.labelZh &&
            labelEn == other.labelEn &&
            valueZh == other.valueZh &&
            valueEn == other.valueEn &&
            badgeZh == other.badgeZh &&
            badgeEn == other.badgeEn &&
            actionLabelZh == other.actionLabelZh &&
            actionLabelEn == other.actionLabelEn &&
            actionBusy == other.actionBusy &&
            showProgress == other.showProgress &&
            progressTextZh == other.progressTextZh &&
            progressTextEn == other.progressTextEn &&
            std::abs(progress - other.progress) <= 0.001f;
    }
};

struct PluginStatus {
    int32_t state = GKM_PLUGIN_STATE_UNINITIALIZED;
    std::vector<PluginStatusRowItem> rows;

    // Host-managed plugin package updater state (universal across all loaded plugins).
    std::wstring pluginVersion;
    std::wstring stagedPluginVersion;
    bool pluginUpdateConfigured = false;
    bool pluginChecking = false;
    bool pluginDownloading = false;
    bool pluginUpdatePending = false;
    bool pluginAbiIncompatible = false;
    bool pluginRemoteDisabled = false;
    bool pluginRemoteDeprecated = false;
    float pluginDownloadProgress = -1.0f;

    bool operator==(const PluginStatus& other) const {
        return state == other.state &&
            rows == other.rows &&
            pluginVersion == other.pluginVersion &&
            stagedPluginVersion == other.stagedPluginVersion &&
            pluginUpdateConfigured == other.pluginUpdateConfigured &&
            pluginChecking == other.pluginChecking &&
            pluginDownloading == other.pluginDownloading &&
            pluginUpdatePending == other.pluginUpdatePending &&
            pluginAbiIncompatible == other.pluginAbiIncompatible &&
            pluginRemoteDisabled == other.pluginRemoteDisabled &&
            pluginRemoteDeprecated == other.pluginRemoteDeprecated &&
            std::abs(pluginDownloadProgress - other.pluginDownloadProgress) <= 0.001f;
    }
};

struct PluginAboutInfo {
    std::wstring id;
    std::wstring nameZh;
    std::wstring nameEn;
    std::wstring version;
    std::wstring descriptionZh;
    std::wstring descriptionEn;
    std::wstring license;
    std::wstring upstream;
    std::wstring dataSource;
    std::wstring logFilename;
    std::wstring homepageUrl;

    [[nodiscard]] const std::wstring& Name(Locale locale) const {
        if (locale == Locale::En) return !nameEn.empty() ? nameEn : nameZh;
        return !nameZh.empty() ? nameZh : nameEn;
    }

    [[nodiscard]] const std::wstring& Description(Locale locale) const {
        if (locale == Locale::En) return !descriptionEn.empty() ? descriptionEn : descriptionZh;
        return !descriptionZh.empty() ? descriptionZh : descriptionEn;
    }
};

struct PluginSavedValues {
    std::unordered_map<std::string, bool> boolValues;
    std::unordered_map<std::string, int32_t> intValues;
    std::unordered_map<std::string, float> floatValues;
    std::unordered_map<std::string, std::wstring> stringValues;
};

struct PluginPanelState {
    std::string pluginId;
    std::vector<PluginChoice> plugins;
    bool supportsReload = false;
    std::vector<PluginTabDef> tabs;
    std::vector<PluginSettingDef> settings;
    std::unordered_map<std::string, bool> boolValues;
    std::unordered_map<std::string, bool> savedBoolValues;
    std::unordered_map<std::string, int32_t> intValues;
    std::unordered_map<std::string, int32_t> savedIntValues;
    std::unordered_map<std::string, float> floatValues;
    std::unordered_map<std::string, float> savedFloatValues;
    std::unordered_map<std::string, std::wstring> stringValues;
    std::unordered_map<std::string, std::wstring> savedStringValues;
    PluginStatus status{};
    PluginAboutInfo about{};
    AccentTheme theme = AccentTheme::Cyan;
    Locale locale = Locale::Zh;
};

struct PluginPanelCallbacks {
    std::function<void(const std::string& pluginId)> onSelectPlugin;
    std::function<void(const PluginSavedValues& values)> onSave;
    std::function<void()> onResetAll;
    std::function<void()> onReload;
    std::function<void(const std::string& actionId)> onInvokeAction;
    std::function<void()> onCheckPluginUpdate;
    std::function<void()> onOpenDir;
    std::function<void()> onOpenLog;
    std::function<void()> onOpenHomepage;
    std::function<void()> onClose;
    std::function<void()> onDragStart;
    std::function<void(bool active)> onInputFocus;
};

struct PluginPanelStrings {
    std::wstring headerTitle;
    std::wstring headerSubtitle;
    std::wstring dirtyBadge;
    std::wstring masterEnabled;
    std::wstring restartBadge;
    std::wstring closeTooltip;
    std::wstring contextClose;
    std::wstring saveBtn;
    std::wstring resetBtn;
    std::wstring saveTooltip;
    std::wstring resetAllTooltip;
    std::wstring savedToast;
    std::wstring resetToast;
    std::wstring reloadedToast;
    std::wstring reloadBtn;
    std::wstring badgeReady;
    std::wstring badgeRestartPending;
    std::wstring badgeDownloading;
    std::wstring badgeChecking;
    std::wstring badgeAbiRequired;
    std::wstring badgeDeprecated;
    std::wstring badgeUnconfigured;
    std::wstring badgeDisabled;
    std::wstring noVersion;
    std::wstring phaseDownloading;
    std::wstring pluginNotLoadedToast;
    std::wstring pluginCheckStartedToast;
    std::wstring actionInvokedToast;
    std::wstring pluginUnconfiguredHint;
    std::wstring infoTooltip;
    std::wstring switchPluginTooltip;
    std::wstring aboutTitlePrefix;
    std::wstring aboutIdLabel;
    std::wstring aboutLicenseLabel;
    std::wstring aboutUpstreamLabel;
    std::wstring aboutDataSourceLabel;
    std::wstring aboutLogLabel;
    std::wstring aboutOpenDirBtn;
    std::wstring aboutOpenLogBtn;
    std::wstring aboutHomepageBtn;
    std::wstring aboutCheckUpdateBtn;
    std::wstring aboutNoHomepageToast;
    std::wstring rowPluginLabel;
    std::wstring shortCheckBtn;
    std::wstring resetItemBadge;
};

[[nodiscard]] inline const PluginPanelStrings& GetStrings(Locale locale) {
    static const PluginPanelStrings zh{
        .headerTitle = L"插件面板",
        .headerSubtitle = L"Ctrl+F11",
        .dirtyBadge = L"未保存",
        .masterEnabled = L"启用",
        .restartBadge = L"重启",
        .closeTooltip = L"关闭面板 (Ctrl+F11 重新唤出)",
        .contextClose = L"关闭",
        .saveBtn = L"保存配置",
        .resetBtn = L"重置全部",
        .saveTooltip = L"保存修改到插件配置文件",
        .resetAllTooltip = L"恢复所有插件选项为默认值",
        .savedToast = L"✓ 配置已保存",
        .resetToast = L"已重置为默认值",
        .reloadedToast = L"✓ 已重载数据",
        .reloadBtn = L"重载数据",
        .badgeReady = L"就绪",
        .badgeRestartPending = L"待重启",
        .badgeDownloading = L"下载中",
        .badgeChecking = L"检查中",
        .badgeAbiRequired = L"需更新主程序",
        .badgeDeprecated = L"已弃用",
        .badgeUnconfigured = L"待配置源",
        .badgeDisabled = L"已禁用",
        .noVersion = L"未安装",
        .phaseDownloading = L"正在下载",
        .pluginNotLoadedToast = L"当前没有已加载的插件",
        .pluginCheckStartedToast = L"已发起插件更新检查",
        .actionInvokedToast = L"已触发操作",
        .pluginUnconfiguredHint = L"待配置源",
        .infoTooltip = L"关于插件 / 快捷入口",
        .switchPluginTooltip = L"切换插件",
        .aboutTitlePrefix = L"关于 ",
        .aboutIdLabel = L"插件标识",
        .aboutLicenseLabel = L"开源协议",
        .aboutUpstreamLabel = L"上游基准",
        .aboutDataSourceLabel = L"数据来源",
        .aboutLogLabel = L"运行日志",
        .aboutOpenDirBtn = L"打开目录",
        .aboutOpenLogBtn = L"查看日志",
        .aboutHomepageBtn = L"项目主页",
        .aboutCheckUpdateBtn = L"检查更新",
        .aboutNoHomepageToast = L"尚未在 plugin.json 中配置主页链接",
        .rowPluginLabel = L"插件本体",
        .shortCheckBtn = L"检查",
        .resetItemBadge = L"重置",
    };

    static const PluginPanelStrings en{
        .headerTitle = L"Plugins",
        .headerSubtitle = L"Ctrl+F11",
        .dirtyBadge = L"Unsaved",
        .masterEnabled = L"Enable",
        .restartBadge = L"Restart",
        .closeTooltip = L"Close panel (Press Ctrl+F11 to reopen)",
        .contextClose = L"Close",
        .saveBtn = L"Save Config",
        .resetBtn = L"Reset All",
        .saveTooltip = L"Save changes to plugin config",
        .resetAllTooltip = L"Reset all plugin settings to defaults",
        .savedToast = L"✓ Saved Successfully",
        .resetToast = L"Reset to Defaults",
        .reloadedToast = L"✓ Reloaded Data",
        .reloadBtn = L"Reload Data",
        .badgeReady = L"Ready",
        .badgeRestartPending = L"Restart Pending",
        .badgeDownloading = L"Downloading",
        .badgeChecking = L"Checking",
        .badgeAbiRequired = L"Core Update Req.",
        .badgeDeprecated = L"Deprecated",
        .badgeUnconfigured = L"Unconfigured",
        .badgeDisabled = L"Disabled",
        .noVersion = L"Not Installed",
        .phaseDownloading = L"Downloading",
        .pluginNotLoadedToast = L"No plugins loaded",
        .pluginCheckStartedToast = L"Plugin update check started",
        .actionInvokedToast = L"Action triggered",
        .pluginUnconfiguredHint = L"No Feed",
        .infoTooltip = L"About plugin & shortcuts",
        .switchPluginTooltip = L"Switch plugin",
        .aboutTitlePrefix = L"About ",
        .aboutIdLabel = L"Plugin ID",
        .aboutLicenseLabel = L"License",
        .aboutUpstreamLabel = L"Upstream",
        .aboutDataSourceLabel = L"Data Source",
        .aboutLogLabel = L"Log File",
        .aboutOpenDirBtn = L"Open Folder",
        .aboutOpenLogBtn = L"View Log",
        .aboutHomepageBtn = L"Homepage",
        .aboutCheckUpdateBtn = L"Check Update",
        .aboutNoHomepageToast = L"No homepage URL configured in plugin.json",
        .rowPluginLabel = L"Plugin Binary",
        .shortCheckBtn = L"Check",
        .resetItemBadge = L"Reset",
    };

    return locale == Locale::En ? en : zh;
}

[[nodiscard]] inline const PluginSettingDef* FindSetting(const PluginPanelState& state, std::string_view id) {
    for (const auto& def : state.settings) {
        if (def.id == id) return &def;
    }
    return nullptr;
}

[[nodiscard]] inline bool GetBoolValue(const PluginPanelState& state, const std::string& id, bool fallback = false) {
    if (auto it = state.boolValues.find(id); it != state.boolValues.end()) {
        return it->second;
    }
    return fallback;
}

[[nodiscard]] inline int32_t GetIntValue(const PluginPanelState& state, const std::string& id, int32_t fallback = 0) {
    if (auto it = state.intValues.find(id); it != state.intValues.end()) {
        return it->second;
    }
    return fallback;
}

[[nodiscard]] inline float GetFloatValue(const PluginPanelState& state, const std::string& id, float fallback = 0.0f) {
    if (auto it = state.floatValues.find(id); it != state.floatValues.end()) {
        return it->second;
    }
    return fallback;
}

[[nodiscard]] inline std::wstring GetStringValue(const PluginPanelState& state, const std::string& id) {
    if (auto it = state.stringValues.find(id); it != state.stringValues.end()) {
        return it->second;
    }
    return {};
}

[[nodiscard]] inline bool IsSettingEnabled(const PluginPanelState& state, const PluginSettingDef& def) {
    if (def.dependsOn.empty()) return true;
    const PluginSettingDef* parent = FindSetting(state, def.dependsOn);
    if (!parent) return true;
    if (!IsSettingEnabled(state, *parent)) return false;
    return GetBoolValue(state, parent->id, parent->defaultBool);
}

[[nodiscard]] inline bool IsSettingDirty(const PluginPanelState& state, const PluginSettingDef& def) {
    if (def.type == GKM_PLUGIN_SETTING_BOOLEAN) {
        const bool cur = GetBoolValue(state, def.id, def.defaultBool);
        auto it = state.savedBoolValues.find(def.id);
        const bool saved = (it != state.savedBoolValues.end()) ? it->second : def.defaultBool;
        return cur != saved;
    }
    if (def.type == GKM_PLUGIN_SETTING_INTEGER || def.type == GKM_PLUGIN_SETTING_SELECT) {
        const int32_t cur = GetIntValue(state, def.id, def.defaultInt);
        auto it = state.savedIntValues.find(def.id);
        const int32_t saved = (it != state.savedIntValues.end()) ? it->second : def.defaultInt;
        return cur != saved;
    }
    if (def.type == GKM_PLUGIN_SETTING_DECIMAL) {
        const float cur = GetFloatValue(state, def.id, def.defaultFloat);
        auto it = state.savedFloatValues.find(def.id);
        const float saved = (it != state.savedFloatValues.end()) ? it->second : def.defaultFloat;
        return std::abs(cur - saved) > 0.0005f;
    }
    if (def.type == GKM_PLUGIN_SETTING_STRING) {
        const std::wstring cur = GetStringValue(state, def.id);
        auto it = state.savedStringValues.find(def.id);
        const std::wstring saved = (it != state.savedStringValues.end()) ? it->second : def.defaultString;
        return cur != saved;
    }
    return false;
}

[[nodiscard]] inline bool IsTabDirty(const PluginPanelState& state, uint32_t tabIndex) {
    for (const auto& def : state.settings) {
        if (def.id == "enabled") continue;
        if (def.tabIndex == tabIndex && IsSettingDirty(state, def)) {
            return true;
        }
    }
    return false;
}

[[nodiscard]] inline bool IsAnyDirty(const PluginPanelState& state) {
    for (const auto& def : state.settings) {
        if (IsSettingDirty(state, def)) return true;
    }
    return false;
}

[[nodiscard]] inline std::wstring FormatDownloadProgressLabel(
    const PluginPanelStrings& str,
    float progress)
{
    if (progress >= 0.0f) {
        wchar_t buf[64]{};
        const int pct = std::clamp(static_cast<int>(std::lround(progress * 100.0f)), 0, 100);
        std::swprintf(buf, 64, L"%ls %d%%", str.phaseDownloading.c_str(), pct);
        return buf;
    }
    return str.phaseDownloading + L"…";
}

} // namespace PluginPanelUI
