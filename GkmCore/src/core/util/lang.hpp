#pragma once

#include <string_view>

namespace Lang {

bool IsChinese();

struct Text {
    inline static const std::wstring_view Ok = IsChinese() ? L"知道了" : L"OK";
    inline static const std::wstring_view RestartNow = IsChinese() ? L"重启游戏" : L"Restart now";
    inline static const std::wstring_view NoticeTitleInitFailed =
        IsChinese() ? L"初始化失败" : L"Initialization failed";
    inline static const std::wstring_view NoticeHookMayBeOutdated = IsChinese()
        ? L"Hook 可能已随游戏版本更新失效。请重启游戏重试；若仍失败，请关闭其他插件后重试"
        : L"The hook may have stopped working after a game update. Restart the "
          L"game and retry; if it still fails, close other plugins and retry";
    inline static const std::wstring_view NoticeTitleHookAttachFailed =
        IsChinese() ? L"Hook 挂载失败" : L"Hook installation failed";
    inline static const std::wstring_view NoticeHookAttachFailed = IsChinese()
        ? L"部分 Hook 未能成功安装，可能受本次启动内存地址冲突或外部注入影响。建议重启游戏重试；"
          L"若频繁出现，请关闭其他插件或安全软件后重试"
        : L"Some hooks failed to install, likely due to a startup memory layout conflict "
          L"or external injection. Restart the game to retry; if it persists, close other "
          L"plugins or security software";
    inline static const std::wstring_view NoticeMethodResolutionFailed = IsChinese()
        ? L"解析失败，继续游戏可能会引发游戏异常，建议立即关闭游戏并删除或者更新插件"
        : L"Resolution failed. Continuing may cause game anomalies; close the "
          L"game and remove or update the plugin";
    inline static const std::wstring_view NoticePluginConflict = IsChinese()
        ? L"初始化失败，可能与环境中其他插件（如其它代理 DLL 或窗口解锁插件）冲突。本插件已跳过挂载，游戏将继续运行"
        : L"Initialization failed, possibly due to a conflict with another plugin "
          L"(such as another proxy DLL or window-unlock mod). Hook attachment was "
          L"skipped and the game will continue running";
    inline static const std::wstring_view NoticeTitleChanged = IsChinese() ? L"设置已变更" : L"Settings changed";
    inline static const std::wstring_view NoticeSettingsWillApply = IsChinese()
        ? L"「全局启用 Hook」状态已变更，将在下次启动游戏时生效"
        : L"The global hook setting changed; it will take effect next time "
          L"you launch the game";
    inline static const std::wstring_view NoticeLogChangedWillApply = IsChinese()
        ? L"「启用调试日志」状态已变更，将在下次启动游戏时生效"
        : L"The debug log setting changed; it will take effect next time "
          L"you launch the game";
    inline static const std::wstring_view NoticeTitleSettings = IsChinese() ? L"设置未生效" : L"Settings not applied";
    inline static const std::wstring_view NoticeSettingsDisabled = IsChinese()
        ? L"请先在配置界面（Ctrl+F12）启用 Hook，修改设置后需要重启游戏才能生效"
        : L"Please enable the hook in the settings window (Ctrl+F12), then "
          L"restart the game for the changes to take effect";
    inline static const std::wstring_view NoticeSettingsRestart = IsChinese()
        ? L"配置修改后需要重启游戏才能生效，重启后即可切换全屏"
        : L"Settings take effect after restarting the game; fullscreen can "
          L"then be toggled";
    inline static const std::wstring_view NoticeTitleNotReady = IsChinese() ? L"暂时无法切换" : L"Not available yet";
    inline static const std::wstring_view NoticeEnterLobby = IsChinese()
        ? L"请先进入游戏大厅主界面，之后才能切换全屏模式"
        : L"Enter the game lobby (main screen) first, then fullscreen can be "
          L"toggled";
    inline static const std::wstring_view NoticeEnterPortraitScene = IsChinese()
        ? L"当前游戏处于横屏场景，无法启用强制横屏。请先返回竖屏场景后重新进入；若仍出现此提示，请重启游戏"
        : L"The game is currently in a landscape scene, so forced landscape "
          L"cannot be enabled. Return to a portrait scene and try again; if "
          L"this persists, restart the game";
    inline static const std::wstring_view NoticeTitleConfigCorrupted =
        IsChinese() ? L"配置文件损坏" : L"Config file corrupted";
    inline static const std::wstring_view NoticeConfigCorrupted = IsChinese()
        ? L"config.json 包含无效内容，已使用默认值。请删除该文件后按 Ctrl+F12 保存以重新生成"
        : L"config.json contains invalid entries; defaults are used. Delete the "
          L"file, then press Ctrl+F12 and save to regenerate it";
    inline static const std::wstring_view NoticeTitleUpdateAvailable =
        IsChinese() ? L"发现新版本" : L"Update available";
    inline static const std::wstring_view UpdateDownload =
        IsChinese() ? L"前往下载" : L"Download";
    inline static const std::wstring_view UpdateLater =
        IsChinese() ? L"暂不" : L"Later";
    inline static const std::wstring_view NoticeTitleRemote =
        IsChinese() ? L"通知" : L"Notice";
    inline static const std::wstring_view NoticeViewDetails =
        IsChinese() ? L"查看详情" : L"View details";
};

} // namespace Lang
