#pragma once

#include "core/config/enums.hpp"
#include "view/common/utils.hpp"

#include <d2d1.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace LiveBarUI {

using D2dUI::AccentTheme;
using D2dUI::HexColor;
using D2dUI::Locale;
using D2dUI::RgbaColor;

using Config::Enums::LiveExpandMode;
using Config::Enums::LiveHudStyle;
using Config::Enums::LiveSweatRemove;

enum class LiveTool {
    None = 0,
    Viewport,
    Effect,
    Supersampling,
    Photo,
    Step,
};

struct ViewState {
    bool playing = false;
    bool ended = false;
    bool recording = false;
    LiveExpandMode viewportMode = LiveExpandMode::Fill;
    float nativeAspect = 2.35f;
    LiveSweatRemove sweatLevel = LiveSweatRemove::Off;
    int photoRatio = 1;
    int photoFitMode = 0;
    int photoMaxRes = 3840;
    LiveHudStyle style = LiveHudStyle::Compact;
    AccentTheme theme = AccentTheme::Cyan;
    Locale locale = Locale::Zh;
    int sourceWidth = 0;
    int sourceHeight = 0;
    float supersample = 1.0f;
    float seekStep = 10.0f;
    float playbackRate = 1.0f;
    double currentTime = 0.0;
    double duration = 180.0;
    std::wstring musicTitle;
    std::wstring musicArtist;
    bool hasReceivedTitle = false;
};

struct Callbacks {
    std::function<void(bool playing)> onPlayPause;
    std::function<void(double seconds)> onSeek;
    std::function<void(double delta)> onSkipBy;
    std::function<void(float seconds)> onSetSeekStep;
    std::function<void(LiveExpandMode mode)> onSetViewportMode;
    std::function<void(LiveSweatRemove level)> onSetSweatLevel;
    std::function<void(float ratio)> onSetSupersample;
    std::function<void(int ratio, int fitMode, int maxRes)> onSetPhotoConfig;
    std::function<void(LiveHudStyle style)> onSetStyle;
    std::function<void()> onClose;
    std::function<void()> onDragStart;
    std::function<void()> onReanchor;
    std::function<void(bool active)> onInputFocus;
};

struct OptionItem {
    double value = 0.0;
    std::wstring labelZh;
    std::wstring labelEn;

    const std::wstring& Label(Locale loc) const {
        return loc == Locale::Zh ? labelZh : labelEn;
    }
};

struct ThemePalette {
    D2D1_COLOR_F accent{};
    D2D1_COLOR_F accentBright{};
    D2D1_COLOR_F accentChip{};
    D2D1_COLOR_F accentToggle{};
    D2D1_COLOR_F accentToggleHover{};
    std::array<D2D1_COLOR_F, 3> seekFill{};
    std::array<D2D1_COLOR_F, 7> ringGrad{};
};

inline ThemePalette GetThemePalette(AccentTheme theme) {
    if (theme == AccentTheme::Orange) {
        return ThemePalette{
            .accent = HexColor(0xFF8232),
            .accentBright = HexColor(0xFFA05C),
            .accentChip = RgbaColor(255, 130, 50, 0.188f),
            .accentToggle = RgbaColor(255, 130, 50, 0.149f),
            .accentToggleHover = RgbaColor(255, 130, 50, 0.204f),
            .seekFill = {HexColor(0xF06E28), HexColor(0xFF8232), HexColor(0xFFA05C)},
            .ringGrad = {
                HexColor(0xED7525),
                HexColor(0xE15963),
                HexColor(0xCF427E),
                HexColor(0xB5318B),
                HexColor(0x962C8D),
                HexColor(0x712E85),
                HexColor(0x483174),
            },
        };
    }
    return ThemePalette{
        .accent = HexColor(0x22D3EE),
        .accentBright = HexColor(0x67E8F9),
        .accentChip = RgbaColor(34, 211, 238, 0.188f),
        .accentToggle = RgbaColor(34, 211, 238, 0.149f),
        .accentToggleHover = RgbaColor(34, 211, 238, 0.204f),
        .seekFill = {HexColor(0x06B6D4), HexColor(0x22D3EE), HexColor(0x67E8F9)},
        .ringGrad = {
            HexColor(0x2DD4BF),
            HexColor(0x5EEAD4),
            HexColor(0x22D3EE),
            HexColor(0x0EA5E9),
            HexColor(0x2563EB),
            HexColor(0x4F46E5),
            HexColor(0x3730A3),
        },
    };
}

struct I18nStrings {
    std::wstring playTooltip;
    std::wstring pauseTooltip;
    std::wstring closeTooltip;
    std::wstring toolViewport;
    std::wstring toolViewportLong;
    std::wstring toolViewportLongTooltip;
    std::wstring toolEffect;
    std::wstring toolEffectTooltip;
    std::wstring toolSupersampling;
    std::wstring toolStep;
    std::wstring toolPhoto;
    std::wstring effectOriginal;
    std::wstring effectFace;
    std::wstring effectParticles;
    std::wstring supersample;
    std::wstring supersampleTooltip;
    std::wstring supersampleOutputPrefix;
    std::wstring stepCustom;
    std::wstring stepMinus;
    std::wstring stepPlus;
    std::wstring secondsUnit;
    std::wstring photoAspect;
    std::wstring photoCrop;
    std::wstring photoQuality;
    std::wstring pinPanel;
    std::wstring pinEffectOff;
    std::wstring pinStepOff;
    std::wstring collapseTooltip;
    std::wstring switchStyleTooltip;
    std::wstring nowPlayingSub;
    std::wstring forwardPrefix;
    std::wstring rewindPrefix;
    std::wstring timeSuffix;
};

inline const I18nStrings& GetStrings(Locale loc) {
    static const I18nStrings zh{
        .playTooltip = L"播放 (空格)",
        .pauseTooltip = L"暂停 (空格)",
        .closeTooltip = L"关闭 (Esc)",
        .toolViewport = L"画幅模式",
        .toolViewportLong = L"Live 画幅模式",
        .toolViewportLongTooltip = L"Live 画幅模式 (F9)",
        .toolEffect = L"特效剔除",
        .toolEffectTooltip = L"特效剔除",
        .toolSupersampling = L"渲染超采样 · VLSRP",
        .toolStep = L"跳转步进",
        .toolPhoto = L"拍照与摄影",
        .effectOriginal = L"原始画面",
        .effectFace = L"面部材质",
        .effectParticles = L"流动粒子",
        .supersample = L"渲染超采样",
        .supersampleTooltip = L"渲染超采样 (VLSRP)",
        .supersampleOutputPrefix = L"输出 ",
        .stepCustom = L"自定义",
        .stepMinus = L"减少步长",
        .stepPlus = L"增加步长",
        .secondsUnit = L"秒",
        .photoAspect = L"画幅",
        .photoCrop = L"裁切",
        .photoQuality = L"画质",
        .pinPanel = L"固定面板",
        .pinEffectOff = L"取消固定特效面板",
        .pinStepOff = L"取消固定步进面板",
        .collapseTooltip = L"收起子菜单 (Esc / ›)",
        .switchStyleTooltip = L"切换控制栏样式: 紧凑单行 / 标准双行",
        .nowPlayingSub = L"现场演出 · 2026-10-25",
        .forwardPrefix = L"快进 ",
        .rewindPrefix = L"快退 ",
        .timeSuffix = L" 秒",
    };
    static const I18nStrings en{
        .playTooltip = L"Play (Space)",
        .pauseTooltip = L"Pause (Space)",
        .closeTooltip = L"Close (Esc)",
        .toolViewport = L"Aspect",
        .toolViewportLong = L"Live aspect",
        .toolViewportLongTooltip = L"Live aspect (F9)",
        .toolEffect = L"Effects",
        .toolEffectTooltip = L"Effects",
        .toolSupersampling = L"Supersampling · VLSRP",
        .toolStep = L"Seek step",
        .toolPhoto = L"Photo",
        .effectOriginal = L"Original",
        .effectFace = L"Face material",
        .effectParticles = L"Flow particles",
        .supersample = L"Supersampling",
        .supersampleTooltip = L"Supersampling (VLSRP)",
        .supersampleOutputPrefix = L"Output ",
        .stepCustom = L"Custom",
        .stepMinus = L"Decrease step",
        .stepPlus = L"Increase step",
        .secondsUnit = L"s",
        .photoAspect = L"Aspect",
        .photoCrop = L"Crop",
        .photoQuality = L"Quality",
        .pinPanel = L"Pin panel",
        .pinEffectOff = L"Unpin effects panel",
        .pinStepOff = L"Unpin step panel",
        .collapseTooltip = L"Collapse (Esc / ›)",
        .switchStyleTooltip = L"Switch bar style: Compact (Single Row) / Standard (Two Rows)",
        .nowPlayingSub = L"Live · 2026-10-25",
        .forwardPrefix = L"Forward ",
        .rewindPrefix = L"Rewind ",
        .timeSuffix = L" s",
    };
    return loc == Locale::Zh ? zh : en;
}

inline const std::vector<OptionItem>& ViewportOptions() {
    static const std::vector<OptionItem> opts{
        {static_cast<double>(LiveExpandMode::Fill), L"全屏", L"Fill"},
        {static_cast<double>(LiveExpandMode::Lock16_9), L"16:9", L"16:9"},
        {static_cast<double>(LiveExpandMode::Lock21_9), L"21:9", L"21:9"},
    };
    return opts;
}

inline const std::vector<OptionItem>& EffectOptions() {
    static const std::vector<OptionItem> opts{
        {static_cast<double>(LiveSweatRemove::Off), L"原始", L"Original"},
        {static_cast<double>(LiveSweatRemove::SuppressFace), L"面部材质", L"Face material"},
        {static_cast<double>(LiveSweatRemove::Full), L"流动粒子", L"Flow particles"},
    };
    return opts;
}

inline const std::vector<OptionItem>& SupersamplingOptions() {
    static const std::vector<OptionItem> opts{
        {1, L"1×", L"1×"},
        {2, L"2×", L"2×"},
        {3, L"3×", L"3×"},
        {4, L"4×", L"4×"},
        {8, L"8×", L"8×"},
    };
    return opts;
}

inline const std::vector<OptionItem>& StepPresetOptions() {
    static const std::vector<OptionItem> opts{
        {0.02, L"0.02 秒", L"0.02 s"},
        {0.1, L"0.1 秒", L"0.1 s"},
        {1, L"1 秒", L"1 s"},
        {5, L"5 秒", L"5 s"},
    };
    return opts;
}

inline const std::vector<OptionItem>& PhotoAspectOptions() {
    static const std::vector<OptionItem> opts{
        {1, L"16:9", L"16:9"},
        {2, L"21:9", L"21:9"},
        {3, L"全屏", L"Fill"},
    };
    return opts;
}

inline const std::vector<OptionItem>& PhotoCropFlyoutOptions() {
    static const std::vector<OptionItem> opts{
        {0, L"居中裁切", L"Center crop"},
        {1, L"边缘延展", L"Edge extend"},
    };
    return opts;
}

inline const std::vector<OptionItem>& PhotoCropInlineOptions() {
    static const std::vector<OptionItem> opts{
        {0, L"居中", L"Center"},
        {1, L"延展", L"Extend"},
    };
    return opts;
}

inline const std::vector<OptionItem>& PhotoResolutionOptions() {
    static const std::vector<OptionItem> opts{
        {0, L"原画", L"Native"},
        {1920, L"1080P", L"1080P"},
        {2560, L"2K", L"2K"},
        {3840, L"4K", L"4K"},
    };
    return opts;
}

inline int MapPhotoResolution(int maxRes) {
    if (maxRes <= 0) return 0;
    if (maxRes >= 3840) return 3840;
    if (maxRes >= 2560) return 2560;
    if (maxRes >= 1920) return 1920;
    return 0;
}

inline std::wstring FormatTimecode(double seconds, bool roundUp = false, bool alwaysShowHours = true) {
    const double safe = std::max(0.0, std::isfinite(seconds) ? seconds : 0.0);
    const int total = static_cast<int>(roundUp ? std::ceil(safe) : std::floor(safe));
    const int hours = total / 3600;
    const int minutes = (total % 3600) / 60;
    const int secs = total % 60;
    wchar_t buf[32]{};
    if (alwaysShowHours || hours > 0) {
        std::swprintf(buf, 32, L"%d:%02d:%02d", hours, minutes, secs);
    } else {
        std::swprintf(buf, 32, L"%02d:%02d", minutes, secs);
    }
    return buf;
}

inline std::wstring FormatTrimmedFloat(double value) {
    wchar_t buf[32]{};
    const double rounded = std::round(value * 100.0) / 100.0;
    std::swprintf(buf, 32, L"%.2f", rounded);
    std::wstring s(buf);
    while (s.find(L'.') != std::wstring::npos && !s.empty() && s.back() == L'0') {
        s.pop_back();
    }
    if (!s.empty() && s.back() == L'.') {
        s.pop_back();
    }
    return s;
}

inline std::wstring FormatStepValue(double value) {
    return FormatTrimmedFloat(std::clamp(std::isfinite(value) ? value : 10.0, 0.01, 99.0));
}

inline std::wstring FormatRatioValue(double value) {
    return FormatTrimmedFloat(std::clamp(std::isfinite(value) ? value : 1.0, 1.0, 16.0));
}

inline std::wstring FormatMultiplier(double value) {
    const double safe = std::isfinite(value) ? value : 1.0;
    wchar_t buf[32]{};
    std::swprintf(buf, 32, L"%.2f x", safe);
    return buf;
}

inline std::wstring FormatOutputResolution(double rate) {
    const double safe = std::isfinite(rate) ? rate : 1.0;
    const int w = static_cast<int>(std::llround(1920.0 * safe));
    const int h = static_cast<int>(std::llround(1080.0 * safe));
    wchar_t buf[48]{};
    std::swprintf(buf, 48, L"%d×%d", w, h);
    return buf;
}

inline float GetNextStepValue(float current, bool isIncrement) {
    if (isIncrement) {
        if (current < 0.095f) return std::round((current + 0.01f) * 100.0f) / 100.0f;
        if (current < 0.95f) return std::round((current + 0.1f) * 100.0f) / 100.0f;
        return std::round((current + 1.0f) * 100.0f) / 100.0f;
    }
    if (current > 1.001f) return std::round((current - 1.0f) * 100.0f) / 100.0f;
    if (current > 0.95f) return 0.9f;
    if (current > 0.101f) return std::round((current - 0.1f) * 100.0f) / 100.0f;
    if (current > 0.095f) return 0.09f;
    return std::round((current - 0.01f) * 100.0f) / 100.0f;
}

} // namespace LiveBarUI
