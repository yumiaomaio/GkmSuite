#pragma once

#include "core/config/footer.hpp"
#include "view/common/utils.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <string>

namespace FooterUI {

using AccentTheme = D2dUI::AccentTheme;
using Locale = D2dUI::Locale;

enum class FooterTab {
    Global = 0,
    Left = 1,
    Right = 2,
};

struct FooterState {
    Config::FooterData data{};
    Config::FooterData saved{};
    AccentTheme theme = AccentTheme::Cyan;
    Locale locale = Locale::Zh;
};

struct FooterCallbacks {
    std::function<void(const Config::FooterData& next)> onChange;
    std::function<void()> onSave;
    std::function<void()> onResetAll;
    std::function<void()> onClose;
    std::function<void()> onDragStart;
    std::function<void(bool active)> onInputFocus;
};

struct FooterStrings {
    std::wstring headerTitle;
    std::wstring headerSubtitle;
    std::wstring dirtyBadge;
    std::wstring masterEnabled;
    std::wstring tabGlobal;
    std::wstring tabLeft;
    std::wstring tabRight;
    std::wstring resetGroupBtn;
    std::wstring resetGroupTooltip;
    std::wstring gather;
    std::wstring scale;
    std::wstring gap;
    std::wstring y;
    std::wstring positionFineTune;
    std::wstring leftX;
    std::wstring leftY;
    std::wstring leftScale;
    std::wstring rightX;
    std::wstring rightY;
    std::wstring rightScale;
    std::wstring unitPx;
    std::wstring saveBtn;
    std::wstring resetBtn;
    std::wstring saveTooltip;
    std::wstring resetAllTooltip;
    std::wstring resetTooltip;
    std::wstring stepperResetTooltip;
    std::wstring closeTooltip;
    std::wstring contextClose;
    std::wstring saveStatusSuccess;
    std::wstring resetStatusSuccess;
};

inline const FooterStrings& GetFooterStrings(Locale locale) {
    static const FooterStrings zh{
        .headerTitle = L"页脚布局调试",
        .headerSubtitle = L"F6",
        .dirtyBadge = L"未保存",
        .masterEnabled = L"覆盖布局",
        .tabGlobal = L"全局布局",
        .tabLeft = L"左侧按钮组",
        .tabRight = L"右侧菜单组",
        .resetGroupBtn = L"复位本组",
        .resetGroupTooltip = L"仅将当前分组的参数恢复默认值",
        .gather = L"聚合度",
        .scale = L"整体缩放",
        .gap = L"间距",
        .y = L"垂直",
        .positionFineTune = L"位置微调 (像素)",
        .leftX = L"水平 X",
        .leftY = L"垂直 Y",
        .leftScale = L"独立缩放",
        .rightX = L"水平 X",
        .rightY = L"垂直 Y",
        .rightScale = L"独立缩放",
        .unitPx = L"px",
        .saveBtn = L"保存配置",
        .resetBtn = L"重置全部",
        .saveTooltip = L"保存修改到配置文件",
        .resetAllTooltip = L"放弃修改并恢复为默认值",
        .resetTooltip = L"重置为默认值",
        .stepperResetTooltip = L"点击复位 / 左右拖拽微调",
        .closeTooltip = L"关闭面板 (F6 重新唤出)",
        .contextClose = L"关闭 (Esc)",
        .saveStatusSuccess = L"✓ 配置已保存",
        .resetStatusSuccess = L"已重置为默认值",
    };

    static const FooterStrings en{
        .headerTitle = L"Footer Tuning",
        .headerSubtitle = L"F6",
        .dirtyBadge = L"Unsaved",
        .masterEnabled = L"Override",
        .tabGlobal = L"Global",
        .tabLeft = L"Left Group",
        .tabRight = L"Right Group",
        .resetGroupBtn = L"Reset Group",
        .resetGroupTooltip = L"Reset only this group to defaults",
        .gather = L"Gather",
        .scale = L"Global Scale",
        .gap = L"Gap",
        .y = L"Vertical (Y)",
        .positionFineTune = L"Position Fine-Tuning (px)",
        .leftX = L"Horizontal (X)",
        .leftY = L"Vertical (Y)",
        .leftScale = L"Scale",
        .rightX = L"Horizontal (X)",
        .rightY = L"Vertical (Y)",
        .rightScale = L"Scale",
        .unitPx = L"px",
        .saveBtn = L"Save Config",
        .resetBtn = L"Reset All",
        .saveTooltip = L"Save changes to config file",
        .resetAllTooltip = L"Discard changes and reset all to defaults",
        .resetTooltip = L"Reset to default",
        .stepperResetTooltip = L"Click to reset / Drag to adjust",
        .closeTooltip = L"Close panel (Press F6 to reopen)",
        .contextClose = L"Close (Esc)",
        .saveStatusSuccess = L"✓ Saved Successfully",
        .resetStatusSuccess = L"Reset to Defaults",
    };

    return locale == Locale::En ? en : zh;
}

inline Config::FooterData ClampFooterData(const Config::FooterData& d) {
    Config::FooterData out = d;
    out.gather = std::clamp(std::isfinite(out.gather) ? out.gather : 1.10f, 0.80f, 2.00f);
    out.scale = std::clamp(std::isfinite(out.scale) ? out.scale : 0.60f, 0.40f, 1.60f);
    out.gap = std::clamp(std::isfinite(out.gap) ? out.gap : 0.0f, -500.0f, 500.0f);
    out.y = std::clamp(std::isfinite(out.y) ? out.y : -20.0f, -500.0f, 500.0f);
    out.leftX = std::clamp(std::isfinite(out.leftX) ? out.leftX : 0.0f, -500.0f, 500.0f);
    out.leftY = std::clamp(std::isfinite(out.leftY) ? out.leftY : 0.0f, -500.0f, 500.0f);
    out.leftScale = std::clamp(std::isfinite(out.leftScale) ? out.leftScale : 1.0f, 0.50f, 1.50f);
    out.rightX = std::clamp(std::isfinite(out.rightX) ? out.rightX : 0.0f, -500.0f, 500.0f);
    out.rightY = std::clamp(std::isfinite(out.rightY) ? out.rightY : 0.0f, -500.0f, 500.0f);
    out.rightScale = std::clamp(std::isfinite(out.rightScale) ? out.rightScale : 1.0f, 0.50f, 1.50f);
    return out;
}

inline bool IsFooterDirty(const Config::FooterData& cur, const Config::FooterData& saved) {
    return cur.enabled != saved.enabled ||
        std::abs(cur.gather - saved.gather) > 0.001f ||
        std::abs(cur.scale - saved.scale) > 0.001f ||
        std::abs(cur.gap - saved.gap) > 0.001f ||
        std::abs(cur.y - saved.y) > 0.001f ||
        std::abs(cur.leftX - saved.leftX) > 0.001f ||
        std::abs(cur.leftY - saved.leftY) > 0.001f ||
        std::abs(cur.leftScale - saved.leftScale) > 0.001f ||
        std::abs(cur.rightX - saved.rightX) > 0.001f ||
        std::abs(cur.rightY - saved.rightY) > 0.001f ||
        std::abs(cur.rightScale - saved.rightScale) > 0.001f;
}

inline std::wstring FormatFloat2(float val) {
    wchar_t buf[32]{};
    std::swprintf(buf, 32, L"%.2f", val);
    return buf;
}

inline std::wstring FormatIntPx(float val) {
    const int rounded = static_cast<int>(std::lround(val));
    wchar_t buf[32]{};
    std::swprintf(buf, 32, L"%d", rounded == 0 ? 0 : rounded);
    return buf;
}

} // namespace FooterUI
