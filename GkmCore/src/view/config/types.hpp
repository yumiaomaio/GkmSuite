#pragma once

#include "core/config/enums.hpp"
#include "core/util/data_dir.hpp"
#include "core/util/version.hpp"
#include "view/common/utils.hpp"

#include <d2d1_1.h>

#include <array>
#include <format>
#include <functional>
#include <string>
#include <vector>

namespace ConfigUI {

template <typename E>
constexpr int EnumVal(E e) {
    return static_cast<int>(e);
}

template <typename E>
constexpr float EnumMinF() {
    return static_cast<float>(Config::EnumMin<E>);
}

template <typename E>
constexpr float EnumMaxF() {
    return static_cast<float>(Config::EnumMax<E>);
}

using Locale = D2dUI::Locale;

enum class SettingType {
    Boolean = 0,
    Integer,
    Decimal,
    Select,
};

enum class SettingSection {
    GeneralWindow = 0,
    LandscapeViewport,
    GraphicsPerformance,
    LiveStage,
    CameraPhoto,
    Experimental,
    DebugWebDump,
};

struct SelectOption {
    int value = 0;
    std::wstring labelZh;
    std::wstring labelEn;

    const std::wstring& Label(Locale loc) const {
        return loc == Locale::En ? labelEn : labelZh;
    }
};

struct SettingDefinition {
    std::string id;
    SettingSection section = SettingSection::GeneralWindow;
    SettingType type = SettingType::Boolean;
    bool boolVal = false;
    int intVal = 0;
    float floatVal = 0.0f;
    float minVal = 0.0f;
    float maxVal = 100.0f;
    float step = 1.0f;
    std::wstring titleZh;
    std::wstring titleEn;
    std::wstring descZh;
    std::wstring descEn;
    std::vector<SelectOption> options;

    const std::wstring& Title(Locale loc) const { return loc == Locale::En ? titleEn : titleZh; }
    const std::wstring& Desc(Locale loc) const { return loc == Locale::En ? descEn : descZh; }
};

struct ConfigPalette {
    D2D1_COLOR_F bgModal{};
    D2D1_COLOR_F textMain{};
    D2D1_COLOR_F textMuted{};
    D2D1_COLOR_F inputBg{};
    D2D1_COLOR_F inputStroke{};
    D2D1_COLOR_F dividerColor{};
    D2D1_COLOR_F btnBg{};
    D2D1_COLOR_F popupBg{};
    D2D1_COLOR_F overlayBackdrop{};
    D2D1_COLOR_F primary{};
    D2D1_COLOR_F gold{};
};

inline ConfigPalette GetConfigPalette(bool lightMode) {
    if (lightMode) {
        return {
            .bgModal = D2dUI::HexColor(0xFFFFFF),
            .textMain = D2dUI::HexColor(0x222222),
            .textMuted = D2dUI::HexColor(0x777777),
            .inputBg = D2dUI::HexColor(0xF4F5F7),
            .inputStroke = D2dUI::HexColor(0xB0B0B0),
            .dividerColor = D2dUI::HexColor(0xE5E5E5),
            .btnBg = D2dUI::HexColor(0xE8E8E8),
            .popupBg = D2dUI::HexColor(0xFFFFFF),
            .overlayBackdrop = D2dUI::RgbaColor(0, 0, 0, 0.45f),
            .primary = D2dUI::HexColor(0xF78E1E),
            .gold = D2dUI::HexColor(0xF5B32B),
        };
    }
    return {
        .bgModal = D2dUI::HexColor(0x161618),
        .textMain = D2dUI::HexColor(0xF0F0F0),
        .textMuted = D2dUI::HexColor(0x888888),
        .inputBg = D2dUI::HexColor(0x1C1C1F),
        .inputStroke = D2dUI::HexColor(0x444444),
        .dividerColor = D2dUI::HexColor(0x2A2A2D),
        .btnBg = D2dUI::HexColor(0x2B2B30),
        .popupBg = D2dUI::HexColor(0x1C1D22),
        .overlayBackdrop = D2dUI::RgbaColor(0, 0, 0, 0.58f),
        .primary = D2dUI::HexColor(0xF78E1E),
        .gold = D2dUI::HexColor(0xF5B32B),
    };
}

inline constexpr size_t kSectionCount = 7;

struct ConfigStrings {
    std::wstring appTitle;
    std::wstring saveBtn;
    std::wstring closeBtn;
    std::wstring menuDark;
    std::wstring menuLight;
    std::wstring menuLangSwitch;
    std::wstring menuRefresh;
    std::wstring menuReset;
    std::wstring menuAbout;
    std::wstring aboutTitle;
    std::wstring aboutText;
    std::wstring savedTitle;
    std::wstring savedMessage;
    std::wstring refreshedToast;
    std::wstring resetToast;
    std::wstring expBadge;
    std::array<std::wstring, kSectionCount> sectionTitles;
};

inline const ConfigStrings& GetConfigStrings(Locale loc) {
    static const ConfigStrings zh{
        .appTitle = L"配置工具",
        .saveBtn = L"保存并应用",
        .closeBtn = L"关闭",
        .menuDark = L"暗黑模式",
        .menuLight = L"亮色模式",
        .menuLangSwitch = L"English",
        .menuRefresh = L"刷新配置",
        .menuReset = L"恢复默认",
        .menuAbout = L"关于",
        .aboutTitle = L"系统信息",
        .aboutText = std::format(L"GkmSuite {}\nhttps://github.com/yumiaomaio/GkmSuite", Version::kVersionWide),
        .savedTitle = L"配置工具",
        .savedMessage = L"> 配置已成功保存并实时应用。",
        .refreshedToast = L"✓ 已从本地配置刷新",
        .resetToast = L"已恢复默认值并已保存生效",
        .expBadge = L"实验",
        .sectionTitles = {
            L"基础与窗口",
            L"横屏与视口",
            L"渲染画质与帧率",
            L"Live 演出与全景",
            L"相机与 HDR 拍照",
            L"实验性优化",
            L"调试与网页抓包",
        },
    };
    static const ConfigStrings en{
        .appTitle = L"CONFIG",
        .saveBtn = L"SAVE",
        .closeBtn = L"CLOSE",
        .menuDark = L"Dark Mode",
        .menuLight = L"Light Mode",
        .menuLangSwitch = L"中文",
        .menuRefresh = L"Refresh",
        .menuReset = L"Reset",
        .menuAbout = L"About",
        .aboutTitle = L"INFORMATION",
        .aboutText = std::format(L"GkmSuite {}\nhttps://github.com/yumiaomaio/GkmSuite", Version::kVersionWide),
        .savedTitle = L"CONFIG",
        .savedMessage = L"> Settings saved and applied successfully.",
        .refreshedToast = L"✓ Refreshed from config",
        .resetToast = L"Reset to defaults and saved",
        .expBadge = L"EXP",
        .sectionTitles = {
            L"GENERAL & WINDOW",
            L"LANDSCAPE & VIEWPORT",
            L"GRAPHICS & PERFORMANCE",
            L"LIVE STAGE & PANORAMA",
            L"CAMERA & HDR PHOTO",
            L"EXPERIMENTAL & TUNING",
            L"DEBUG & WEB DUMP",
        },
    };
    return loc == Locale::En ? en : zh;
}

inline std::vector<SettingDefinition> BuildDefaultSchema() {
    using namespace Config::Enums;

    return {
        // -------------------- General & Window --------------------
        {
            "enabled", SettingSection::GeneralWindow, SettingType::Boolean, true, 0, 0.0f, 0.0f, 1.0f, 1.0f,
            L"全局启用 Hook", L"Global Hook Switch",
            L"总开关；关闭后不再挂载游戏修改，仅保留 Ctrl+F12 配置面板用于后续恢复（需重启游戏 · 默认开启）。",
            L"Master switch; disabling skips all game hooks while keeping Ctrl+F12 settings accessible (restart required · default On).",
            {},
        },
        {
            "platform_spoof", SettingSection::GeneralWindow, SettingType::Select, false,
            EnumVal(PlatformSpoof::Disabled), 0.0f,
            EnumMinF<PlatformSpoof>(), EnumMaxF<PlatformSpoof>(), 1.0f,
            L"平台身份伪装", L"Platform Identity Spoof",
            L"覆写游戏上报的运行平台标识；伪装为 Android / iOS 登录支持免 DMM 启动器直登，但会关闭 DMM 商店与内购（需重启游戏 · 默认禁用）。",
            L"Overrides the reported client platform; spoofing Android / iOS allows launcher-free startup but disables DMM store and in-app purchases (restart required · default Disabled).",
            {
                {EnumVal(PlatformSpoof::Disabled), L"禁用 (Windows / DMM)", L"Disabled (Win / DMM)"},
                {EnumVal(PlatformSpoof::Ios), L"iOS", L"iOS"},
                {EnumVal(PlatformSpoof::Android), L"Android", L"Android"},
            },
        },
        {
            "dmm_shortcut_mode", SettingSection::GeneralWindow, SettingType::Select, false,
            EnumVal(DmmShortcutMode::Disabled), 0.0f,
            EnumMinF<DmmShortcutMode>(), EnumMaxF<DmmShortcutMode>(), 1.0f,
            L"自动生成 DMM 启动快捷方式", L"Auto DMM Shortcut",
            L"经 DMM 启动时自动将启动参数写入 gakumas.lnk，便于后续免启动器直启；含登录凭据请勿分享（实时生效 · 默认关闭）。",
            L"Writes DMM launch parameters to gakumas.lnk for quick relaunch when started via DMM; contains login credentials, do not share (live · default Off).",
            {
                {EnumVal(DmmShortcutMode::Disabled), L"关闭", L"Disabled"},
                {EnumVal(DmmShortcutMode::GameDir), L"游戏目录 (gakumas.lnk)", L"Game Directory (gakumas.lnk)"},
                {EnumVal(DmmShortcutMode::Desktop), L"桌面 (gakumas.lnk)", L"Desktop (gakumas.lnk)"},
            },
        },
        {
            "ui_accent_theme", SettingSection::GeneralWindow, SettingType::Select, false,
            EnumVal(UIAccentTheme::Cyan), 0.0f,
            EnumMinF<UIAccentTheme>(), EnumMaxF<UIAccentTheme>(), 1.0f,
            L"悬浮面板主题色", L"Overlay Accent Theme",
            L"设置 Live 播放条、相机飞控、底部调试栏及全局 Toast 的高亮主色，不影响本配置窗口（实时生效 · 默认霓虹青）。",
            L"Sets the accent color for LiveBar, Camera, Footer panels, and global Toasts; excludes this config window (live · default Neon Cyan).",
            {
                {EnumVal(UIAccentTheme::Cyan), L"霓虹青 (Cyan)", L"Neon Cyan"},
                {EnumVal(UIAccentTheme::Orange), L"活力橙 (Orange)", L"Vibrant Orange"},
            },
        },
        {
            "loading_anim_enabled", SettingSection::GeneralWindow, SettingType::Boolean, true, 0, 0.0f, 0.0f, 1.0f, 1.0f,
            L"F12 过渡加载动画", L"F12 Transition Overlay",
            L"切换无边框全屏横屏与恢复窗口时显示加载动画作为视觉过渡，遮盖分辨率重排闪烁（实时生效 · 默认开启）。",
            L"Displays a loading overlay during F12 borderless landscape transitions to mask viewport resize flicker (live · default On).",
            {},
        },
        {
            "loading_anim_duration", SettingSection::GeneralWindow, SettingType::Decimal, false, 0, 2.0f, 1.0f, 10.0f, 0.5f,
            L"过渡动画时长 (秒)", L"Transition Duration (s)",
            L"F12 过渡动画的持续停留时长，结束后自动淡出 0.5 秒（实时生效 · 范围 1.0–10.0，默认 2.0）。",
            L"Hold duration of the F12 transition animation before a 0.5s fade-out (live · range 1.0–10.0, default 2.0).",
            {},
        },
        // -------------------- Landscape & Viewport --------------------
        {
            "adv_expand", SettingSection::LandscapeViewport, SettingType::Boolean, true, 0, 0.0f, 0.0f, 1.0f, 1.0f,
            L"ADV 剧情横屏铺满", L"ADV Widescreen Fill",
            L"将 ADV 剧情视口扩展铺满横屏；关闭则恢复原版竖屏黑边构图（实时生效 · 快捷键 F9 · 默认开启）。",
            L"Expands the ADV story viewport to fill landscape screens; disable for stock pillarboxed framing (live · F9 · default On).",
            {},
        },
        {
            "adv_2d_expand", SettingSection::LandscapeViewport, SettingType::Boolean, true, 0, 0.0f, 0.0f, 1.0f, 1.0f,
            L"ADV 2D 静态背景拉伸", L"ADV 2D Background Stretch",
            L"将 2D 剧情静态背景图等比裁切铺满横屏；关闭则保留原版背景构图（实时生效 · 默认开启）。",
            L"Expands 2D static ADV backgrounds to fill landscape; disable to keep stock framing (live · default On).",
            {},
        },
        {
            "live_expand_mode", SettingSection::LandscapeViewport, SettingType::Select, false,
            EnumVal(LiveExpandMode::Native), 0.0f,
            EnumMinF<LiveExpandMode>(), EnumMaxF<LiveExpandMode>(), 1.0f,
            L"Live 画幅扩展模式", L"Live Aspect Ratio Mode",
            L"控制 Live 演出的画面比例，支持自适应铺满或锁定 16:9 / 21:9 宽银幕（实时生效 · 快捷键 F9 循环 · 默认原生画幅）。",
            L"Controls Live stage aspect ratio: stock letterbox, full viewport fill, or locked 16:9 / 21:9 cinema framing (live · F9 cycles · default Native).",
            {
                {EnumVal(LiveExpandMode::Native), L"原生画幅 (Letterbox)", L"Native (Letterbox)"},
                {EnumVal(LiveExpandMode::Fill), L"铺满视口 (自适应)", L"Fill Viewport"},
                {EnumVal(LiveExpandMode::Lock16_9), L"锁定 16:9", L"Lock 16:9"},
                {EnumVal(LiveExpandMode::Lock21_9), L"锁定 21:9 (宽银幕)", L"Lock 21:9 (Ultrawide)"},
            },
        },
        {
            "live_focal_strength", SettingSection::LandscapeViewport, SettingType::Decimal, false, 0, 1.0f, 0.5f, 5.0f, 0.1f,
            L"Live 视口焦距补偿强度", L"Live Focal Compensation",
            L"按扩展后的宽高比动态补偿 Live 物理相机焦距，防止宽屏下人物被裁切过近；超宽屏 (>2.35:1) 设过高可能导致补偿失效（实时生效 · 范围 0.5–5.0，默认 1.0）。",
            L"Compensates Live physical focal length for wider aspect ratios to preserve framing; excessive values on >2.35:1 screens may fail (live · range 0.5–5.0, default 1.0).",
            {},
        },
        // -------------------- Graphics & Performance --------------------
        {
            "target_fps", SettingSection::GraphicsPerformance, SettingType::Select, false,
            0, 0.0f, -1.0f, 240.0f, 1.0f,
            L"目标帧率上限", L"Target Frame Rate",
            L"解锁游戏原版 60 FPS 上限；启用离线 Live 录制时会自动退让给 TimeLock 保持定步长精确（实时生效 · 默认跟随游戏）。",
            L"Raises the frame rate cap beyond stock 60 FPS; automatically yields to TimeLock during offline Live recording (live · default Game Default).",
            {
                {0, L"跟随游戏 (30 / 60 FPS)", L"Game Default (30 / 60 FPS)"},
                {60, L"60 FPS", L"60 FPS"},
                {90, L"90 FPS", L"90 FPS"},
                {120, L"120 FPS", L"120 FPS"},
                {144, L"144 FPS", L"144 FPS"},
                {165, L"165 FPS", L"165 FPS"},
                {240, L"240 FPS", L"240 FPS"},
                {-1, L"无上限 (随 VSync/硬件)", L"Unlimited"},
            },
        },
        {
            "vsync_mode", SettingSection::GraphicsPerformance, SettingType::Select, false,
            EnumVal(VSyncMode::GameDefault), 0.0f,
            EnumMinF<VSyncMode>(), EnumMaxF<VSyncMode>(), 1.0f,
            L"垂直同步 (VSync)", L"VSync Mode",
            L"覆写引擎垂直同步计数 (QualitySettings.vSyncCount)；高刷显示器建议设为「每次垂直消隐」并配合目标帧率使用（实时生效 · 默认跟随游戏）。",
            L"Overrides Unity QualitySettings.vSyncCount; on high-refresh monitors use Every VBlank alongside Target Frame Rate (live · default Game Default).",
            {
                {EnumVal(VSyncMode::GameDefault), L"跟随游戏", L"Game Default"},
                {EnumVal(VSyncMode::Off), L"关闭 (不等待垂直同步)", L"Off (0)"},
                {EnumVal(VSyncMode::EveryVBlank), L"每次垂直消隐 (1:1 刷新率)", L"Every VBlank (1)"},
                {EnumVal(VSyncMode::HalfVBlank), L"隔次垂直消隐 (1/2 刷新率)", L"Every 2nd VBlank (2)"},
            },
        },
        {
            "render_supersample_ratio", SettingSection::GraphicsPerformance, SettingType::Decimal, false, 0, 4.0f, 1.0f, 12.0f, 0.5f,
            L"全局 / ADV 渲染超采样", L"Global / ADV Supersampling",
            L"调整 ADV、大厅与摄影场景的渲染纹理像素面积倍率（实际边长按平方根缩放：4.0 = 2x，1.75 ≈ 原版；实时生效 · 范围 1.0–12.0，默认 4.0）。",
            L"RenderTexture pixel-area multiplier for ADV, Home, and Photo scenes; edge scale is sqrt(ratio) (4.0 = 2x, 1.75 ≈ stock · live · range 1.0–12.0, default 4.0).",
            {},
        },
        {
            "live_supersample_ratio", SettingSection::GraphicsPerformance, SettingType::Decimal, false, 0, 4.0f, 1.0f, 12.0f, 0.5f,
            L"Live 演出渲染超采样", L"Live Supersampling",
            L"独立设置 Live 演出场景的渲染纹理像素面积倍率，方便在保持高画质大厅的同时单独控制 Live 显卡负载（实时生效 · 范围 1.0–12.0，默认 4.0）。",
            L"Independent RenderTexture pixel-area multiplier for Live stages to balance GPU load separately from Global/ADV (live · range 1.0–12.0, default 4.0).",
            {},
        },
        {
            "ssr_quality_override", SettingSection::GraphicsPerformance, SettingType::Select, false,
            EnumVal(SsrQualityOverride::GameDefault), 0.0f,
            EnumMinF<SsrQualityOverride>(), EnumMaxF<SsrQualityOverride>(), 1.0f,
            L"屏幕空间反射 (SSR) 精度", L"Screen Space Reflection (SSR)",
            L"覆写屏幕空间反射光线步进上限（低 32 / 中 48 / 高 96 步）；「极高 (256 步)」突破原版上限，减少舞台长距离反射断裂与噪点，GPU 开销较高（实时生效 · 默认跟随游戏）。",
            L"Overrides VLScreenSpaceReflection Hi-Z raymarch steps (32/48/96); Ultra (256 steps) reduces distant reflection cutoffs at higher GPU cost (live · default Game Default).",
            {
                {EnumVal(SsrQualityOverride::GameDefault), L"跟随游戏设置", L"Game Default"},
                {EnumVal(SsrQualityOverride::Off), L"关闭", L"Off"},
                {EnumVal(SsrQualityOverride::Low), L"低 (32 步)", L"Low (32 steps)"},
                {EnumVal(SsrQualityOverride::Medium), L"中 (48 步)", L"Medium (48 steps)"},
                {EnumVal(SsrQualityOverride::High), L"高 (96 步)", L"High (96 steps)"},
                {EnumVal(SsrQualityOverride::Ultra), L"极高 (256 步)", L"Ultra (256 steps)"},
            },
        },
        {
            "shadow_resolution_override", SettingSection::GraphicsPerformance, SettingType::Select, false,
            EnumVal(ShadowResolutionOverride::GameDefault), 0.0f,
            EnumMinF<ShadowResolutionOverride>(), EnumMaxF<ShadowResolutionOverride>(), 1.0f,
            L"主光与角色阴影分辨率", L"Main & Actor Shadow Resolution",
            L"提高主光源与角色专用阴影贴图 (ActorShadowPass) 分辨率，显著消除角色发丝与服饰边缘锯齿；4096 px 对齐包内隐藏 Ultimate 档位（实时生效 · 默认跟随游戏）。",
            L"Overrides URP main light and ActorShadowPass shadowmap resolution to eliminate jagged shadow edges; 4096 px matches the hidden Ultimate tier (live · default Game Default).",
            {
                {EnumVal(ShadowResolutionOverride::GameDefault), L"跟随游戏 (1024 / 2048 px)", L"Game Default (1024 / 2048 px)"},
                {EnumVal(ShadowResolutionOverride::Res2048), L"2048 px (High / VeryHigh)", L"2048 px (High / VeryHigh)"},
                {EnumVal(ShadowResolutionOverride::Res4096), L"4096 px (隐藏 Ultimate 档)", L"4096 px (Ultimate Tier)"},
                {EnumVal(ShadowResolutionOverride::Res8192), L"8192 px (极致，高显存占用)", L"8192 px (Extreme, High VRAM)"},
            },
        },
        {
            "lod_bias_override", SettingSection::GraphicsPerformance, SettingType::Decimal, false,
            0, 0.0f, 0.0f, 4.0f, 0.25f,
            L"模型细节距离 (LOD 倍率)", L"Model LOD Distance Bias",
            L"覆写模型切换低模的距离倍率 (QualitySettings.lodBias)；设为 0 跟随游戏，大于 1.0 可推迟远景舞台道具与人物细节降级跳变（实时生效 · 范围 0.0–4.0，默认 0.0）。",
            L"Overrides QualitySettings.lodBias; 0 uses game default, values >1.0 push low-poly LOD transitions farther away (live · range 0.0–4.0, default 0.0).",
            {},
        },
        {
            "crowd_quality_override", SettingSection::GraphicsPerformance, SettingType::Select, false,
            EnumVal(CrowdQualityOverride::GameDefault), 0.0f,
            EnumMinF<CrowdQualityOverride>(), EnumMaxF<CrowdQualityOverride>(), 1.0f,
            L"舞台观众 3D / 纸片画质", L"Stage Crowd 3D Quality",
            L"独立覆写近景 3D 观众人数上限与远景纸片贴图精度，可在降低分辨率或画质预设时依然保留满场 3D 观众（实时生效 · 默认跟随游戏）。",
            L"Independently overrides Crowd.drawDetailCount and billboard clarity regardless of the global quality preset (live · default Game Default).",
            {
                {EnumVal(CrowdQualityOverride::GameDefault), L"跟随游戏设置", L"Game Default"},
                {EnumVal(CrowdQualityOverride::BillboardLow), L"低 (256 名 3D / 32px 纸片)", L"Low (256 3D / 32px)"},
                {EnumVal(CrowdQualityOverride::BillboardHigh), L"高 (1024 名 3D / 64px 纸片)", L"High (1024 3D / 64px)"},
                {EnumVal(CrowdQualityOverride::Full3D4096), L"超高 (4096 名 全 3D)", L"VeryHigh (4096 Full 3D)"},
                {EnumVal(CrowdQualityOverride::Full3DMax), L"极致 (32768 名 全 3D)", L"Max (32768 Full 3D)"},
            },
        },
        // -------------------- Live Stage & Panorama --------------------
        {
            "live_sweat_remove", SettingSection::LiveStage, SettingType::Select, false,
            EnumVal(LiveSweatRemove::Off), 0.0f,
            EnumMinF<LiveSweatRemove>(), EnumMaxF<LiveSweatRemove>(), 1.0f,
            L"Live 汗水与高光效果", L"Live Sweat & Gloss Effect",
            L"控制演出后半段角色面部的流汗表现；可单独抑制油亮湿润高光并保留汗珠，或彻底移除（实时生效 · 可在 F7 LiveBar 切换 · 默认自然流汗）。",
            L"Controls idol facial sweat effects during Lives; suppress wet sheen while keeping droplets, or remove sweat completely (live · toggleable in F7 LiveBar · default Natural).",
            {
                {EnumVal(LiveSweatRemove::Off), L"关闭 (保留自然流汗)", L"Off (Natural Sweat)"},
                {EnumVal(LiveSweatRemove::SuppressFace), L"仅移除面部湿润高光", L"Suppress Face Sheen"},
                {EnumVal(LiveSweatRemove::Full), L"完全移除汗水效果", L"Full Removal"},
            },
        },
        {
            "live_hud_style", SettingSection::LiveStage, SettingType::Select, false,
            EnumVal(LiveHudStyle::Compact), 0.0f,
            EnumMinF<LiveHudStyle>(), EnumMaxF<LiveHudStyle>(), 1.0f,
            L"LiveBar 播放条样式", L"LiveBar HUD Style",
            L"切换 Live 底部控制栏形态：紧凑单行遮挡更小，标准双行支持固定悬浮抽屉面板；也可直接在播放条右下角切换（实时生效 · 默认紧凑单行）。",
            L"Switches between a minimal single-row bar and a two-row bar with pinnable flyout panels; also toggleable on the bar itself (live · default Compact).",
            {
                {EnumVal(LiveHudStyle::Compact), L"紧凑单行 (零遮挡)", L"Compact (Single Row)"},
                {EnumVal(LiveHudStyle::Capsule), L"标准双行 (可固定面板)", L"Standard (Two Rows)"},
            },
        },
        {
            "live_playback_auto_open", SettingSection::LiveStage, SettingType::Boolean, false, 0, 0.0f, 0.0f, 1.0f, 1.0f,
            L"进入 Live 自动显示播放条", L"Auto-Open Live Playback Bar",
            L"进入独立 Live 模式时自动弹出底部播放控制栏；关闭后仍可随时手动呼出（实时生效 · 快捷键 F7 · 默认关闭）。",
            L"Automatically shows LiveBar upon entering standalone Live mode; can always be toggled manually (live · F7 · default Off).",
            {},
        },
        {
            "live_lyrics_remember", SettingSection::LiveStage, SettingType::Boolean, false, 0, 0.0f, 0.0f, 1.0f, 1.0f,
            L"记住 Live 歌词开关", L"Remember Live Lyrics Toggle",
            L"开启后在 Live 中手动切换歌词显示会被记住，下次进入 Live 自动恢复；关闭则每次回到游戏原生状态（隐藏歌词）。仅独立 Live 生效（实时生效 · 默认关闭）。",
            L"Remembers the in-Live lyrics toggle and restores it on the next Live; when off, every Live starts from the game default (hidden lyrics). Standalone Lives only (live · default Off).",
            {},
        },
        {
            "live_panorama_enabled", SettingSection::LiveStage, SettingType::Boolean, false, 0, 0.0f, 0.0f, 1.0f, 1.0f,
            L"普通 Live 合成全景机位", L"Synthesize Panorama in Regular Live",
            L"为普通 Live 合成官方 Focus / Crane / Stage / Drone 全景机位；多人曲目支持轮切追踪偶像（重进 Live 生效 · Tab / Shift+Tab 切人 · 默认关闭）。",
            L"Synthesizes Focus, Crane, Stage, and Drone Panorama rigs in regular Lives; supports idol cycling in unit songs (next Live · Tab / Shift+Tab · default Off).",
            {},
        },
        {
            "panorama_focus_follow_actor", SettingSection::LiveStage, SettingType::Boolean, false, 0, 0.0f, 0.0f, 1.0f, 1.0f,
            L"Focus 机位跟随角色朝向", L"Focus Camera Follows Idol Facing",
            L"开启后 Focus 机位按偶像骨盆水平朝向平稳绕转；关闭则固定面向舞台世界 +Z 正前方（实时生效 · 快捷键 Ctrl+F · 默认关闭）。",
            L"Smoothly orbits Focus cameras with the idol's facing yaw instead of locking to world +Z stage front (live · Ctrl+F · default Off).",
            {},
        },
        {
            "live_drone_freecam", SettingSection::LiveStage, SettingType::Boolean, false, 0, 0.0f, 0.0f, 1.0f, 1.0f,
            L"接管全景 Drone 为自由飞控", L"Take Over Panorama Drone (6-DOF)",
            L"切入官方或合成全景 Live 的 Drone 机位时解锁碰撞与高度边界，接管 6-DOF 键鼠/手柄飞控；关闭则保留游戏原生操作（实时生效 · 默认关闭）。",
            L"Unlocks bounds and colliders to enable full 6-DOF mouse/keyboard/gamepad flight whenever Panorama Drone is active (live · default Off).",
            {},
        },
        // -------------------- Camera & HDR Photo --------------------
        {
            "photography_camera_auto_open", SettingSection::CameraPhoto, SettingType::Boolean, true, 0, 0.0f, 0.0f, 1.0f, 1.0f,
            L"3D 摄影自动打开飞控面板", L"Auto-Open Camera Panel in 3D Photo",
            L"进入 OutGame 3D 摄影模式时自动显示自由相机飞控悬浮窗；关闭后仍可手动开关（实时生效 · 快捷键 F8 · 默认开启）。",
            L"Automatically opens the camera flight panel upon entering OutGame 3D Photography mode (live · F8 · default On).",
            {},
        },
        {
            "live_drone_auto_open", SettingSection::CameraPhoto, SettingType::Boolean, false, 0, 0.0f, 0.0f, 1.0f, 1.0f,
            L"Live Drone 自动打开飞控面板", L"Auto-Open Camera Panel in Live Drone",
            L"切换至 Live 全景 Drone 机位时自动显示相机飞控悬浮窗；默认关闭以保持演出画面纯净，需要时可手动呼出（实时生效 · 快捷键 F8 · 默认关闭）。",
            L"Automatically opens camera flight controls when switching to Panorama Drone; off by default to keep the stage clean (live · F8 · default Off).",
            {},
        },
        {
            "hdr_photo_on_shutter", SettingSection::CameraPhoto, SettingType::Boolean, false, 0, 0.0f, 0.0f, 1.0f, 1.0f,
            L"快门同步导出 HDR 原片", L"Export Pre-Tonemap HDR on Shutter",
            std::format(L"Live 拍照或 3D 摄影按下快门时，同步截取后处理前的高动态范围纹理保存至 {}/hdr_photos（实时生效 · 默认关闭）。", CONFIG_DIR),
            std::format(L"Captures pre-tonemap HDR textures into {}/hdr_photos on Live & 3D Photography shutters (live · default Off).", CONFIG_DIR),
            {},
        },
        {
            "hdr_photo_format", SettingSection::CameraPhoto, SettingType::Select, false,
            EnumVal(HdrPhotoFormat::UltraHdrJpeg), 0.0f,
            EnumMinF<HdrPhotoFormat>(), EnumMaxF<HdrPhotoFormat>(), 1.0f,
            L"HDR 原片导出格式", L"HDR Export Format",
            std::format(L"指定拍照导出的 HDR 文件格式；Ultra HDR JPEG 需存在 uhdr.dll（winmm.dll 同级或 {}/libultrahdr/ 下），仅选 Ultra HDR 且缺失时自动回退为 HDR PQ PNG（实时生效 · 默认 Ultra HDR JPEG）。", CONFIG_DIR),
            std::format(L"Selects the HDR output format; Ultra HDR JPEG requires uhdr.dll next to winmm.dll or inside {}/libultrahdr/, falling back to HDR PQ PNG when missing in Ultra HDR-only mode (live · default Ultra HDR JPEG).", CONFIG_DIR),
            {
                {EnumVal(HdrPhotoFormat::HdrPqPng), L"仅 HDR PQ PNG", L"HDR PQ PNG Only"},
                {EnumVal(HdrPhotoFormat::LinearExr), L"仅 Linear EXR", L"Linear EXR Only"},
                {EnumVal(HdrPhotoFormat::Both), L"PNG + EXR 两者", L"Both PQ PNG & EXR"},
                {EnumVal(HdrPhotoFormat::UltraHdrJpeg), L"仅 Ultra HDR JPEG", L"Ultra HDR JPEG Only"},
                {EnumVal(HdrPhotoFormat::All), L"PNG + EXR + Ultra HDR", L"All (PNG + EXR + Ultra HDR)"},
            },
        },
        // -------------------- Experimental & Tuning --------------------
        {
            "texture_memory_budget_mb", SettingSection::Experimental, SettingType::Select, false,
            0, 0.0f, 0.0f, 16384.0f, 1.0f,
            L"贴图流送显存预算", L"Texture Streaming VRAM Budget",
            L"覆写 Unity 贴图流送显存上限 (streamingMipmapsMemoryBudget)，解除原版 1024 MB 限制，缓解高画质下频繁卸载贴图导致的模糊与卡顿（实时生效 · 默认跟随游戏）。",
            L"Overrides Unity streamingMipmapsMemoryBudget beyond the stock 1024 MB ceiling to reduce texture thrashing and stutters (live · default Game Default).",
            {
                {0, L"跟随游戏 (1024 MB)", L"Game Default (1024 MB)"},
                {2048, L"2048 MB (2 GB)", L"2048 MB (2 GB)"},
                {4096, L"4096 MB (4 GB)", L"4096 MB (4 GB)"},
                {8192, L"8192 MB (8 GB)", L"8192 MB (8 GB)"},
                {12288, L"12288 MB (12 GB)", L"12288 MB (12 GB)"},
                {16384, L"16384 MB (16 GB)", L"16384 MB (16 GB)"},
            },
        },
        {
            "swing_physics_fix", SettingSection::Experimental, SettingType::Boolean, true,
            0, 0.0f, 0.0f, 1.0f, 1.0f,
            L"摆动物理时基修复", L"Swing Physics Timebase Fix",
            L"将头发、裙摆与饰品物理速度锁定在 60Hz，修复高帧率下物理过快与高频抖动（实时生效 · 默认开启）。",
            L"Keeps hair, skirt, and accessory physics running at 60Hz speed to prevent overly fast motion and jitter at high frame rates (live · default On).",
            {},
        },
        {
            "disable_auto_dynamic_res", SettingSection::Experimental, SettingType::Boolean, false,
            0, 0.0f, 0.0f, 1.0f, 1.0f,
            L"禁用自动动态分辨率轮询", L"Disable Auto Dynamic Resolution",
            L"强制关闭移动端遗留的帧耗时采样与动态分辨率开关 (CampusQualityManager)，在桌面独立显卡上省去无用轮询与画面意外降质（实时生效 · 默认关闭）。",
            L"Forces CampusQualityManager.IsAutoDynamicResolution off to avoid unnecessary per-frame timing polling and resolution drops on desktop GPUs (live · default Off).",
            {},
        },
        {
            "boost_loading_priority", SettingSection::Experimental, SettingType::Boolean, false,
            0, 0.0f, 0.0f, 1.0f, 1.0f,
            L"提升后台资源加载优先级", L"Boost Background Loading Priority",
            L"将资源加载线程优先级锁定为 Highest，阻止游戏将其降至 BelowNormal，有效缓解切场与加载新资源时的微小卡顿（实时生效 · 默认关闭）。",
            L"Locks Application.backgroundLoadingPriority to Highest instead of BelowNormal to reduce hitches during scene transitions (live · default Off).",
            {},
        },
        {
            "d3d12_compute_compat", SettingSection::Experimental, SettingType::Boolean, false, 0, 0.0f, 0.0f, 1.0f, 1.0f,
            L"D3D12 ComputeShader 兼容", L"D3D12 ComputeShader Compat",
            L"使用 -force-d3d12 启动时在运行时将 D3D11 DXBC 计算着色器映射至 Direct3D 12，修复观众等场景黑屏；开启后 HDR 拍照与录制不可用（需重启生效 · 默认关闭）。",
            L"Maps D3D11 DXBC ComputeShaders to Direct3D 12 under -force-d3d12 to fix crowd black screens; disables HDR photo & recording (restart recommended · default Off).",
            {},
        },
        // -------------------- Debug & Web Dump --------------------
        {
            "log_enabled", SettingSection::DebugWebDump, SettingType::Boolean, true, 0, 0.0f, 0.0f, 1.0f, 1.0f,
            L"输出运行诊断日志", L"Enable Diagnostic Log",
            std::format(L"将 Hook 挂载状态、场景切换与异常诊断信息持续写入 {}/gkmhook.log，供排查问题使用（需重启游戏 · 默认开启）。", CONFIG_DIR),
            std::format(L"Writes detailed hook status, scene events, and runtime diagnostics to {}/gkmhook.log for troubleshooting (restart required · default On).", CONFIG_DIR),
            {},
        },
        {
            "html_copy", SettingSection::DebugWebDump, SettingType::Select, false,
            EnumVal(HtmlCopy::Disabled), 0.0f,
            EnumMinF<HtmlCopy>(), EnumMaxF<HtmlCopy>(), 1.0f,
            L"网页 URL 复制与通知", L"WebView URL Copy & Notify",
            L"拦截游戏内 UIToolkit WebView 访问或预加载的页面地址，按所选方式自动写入剪贴板并弹出系统通知（实时生效 · 默认关闭）。",
            L"Intercepts visited and preloaded UIToolkit WebView URLs, copying them to the clipboard with optional system toast notifications (live · default Off).",
            {
                {EnumVal(HtmlCopy::Disabled), L"关闭", L"Disabled"},
                {EnumVal(HtmlCopy::CopyOnly), L"仅复制到剪贴板", L"Copy Only"},
                {EnumVal(HtmlCopy::CopyAndSilentToast), L"复制 + 静音系统通知", L"Copy + Silent Toast"},
                {EnumVal(HtmlCopy::CopyAndAudibleToast), L"复制 + 有声系统通知", L"Copy + Audible Toast"},
            },
        },
        {
            "html_dump_url", SettingSection::DebugWebDump, SettingType::Boolean, false, 0, 0.0f, 0.0f, 1.0f, 1.0f,
            L"记录访问 URL 至文本", L"Dump Visited URLs to File",
            std::format(L"将 WebView 访问与预加载的 URL 连同时间戳追加保存至 {}/html_urls.txt（实时生效 · 默认关闭）。", CONFIG_DIR),
            std::format(L"Appends visited and preloaded WebView URLs with timestamps to {}/html_urls.txt (live · default Off).", CONFIG_DIR),
            {},
        },
        {
            "html_dump_content", SettingSection::DebugWebDump, SettingType::Boolean, false, 0, 0.0f, 0.0f, 1.0f, 1.0f,
            L"导出原始 HTML 文档", L"Dump Raw HTML Documents",
            std::format(L"将游戏内 UIToolkit 解析的完整 HTML 页面源码保存至 {}/html/ 目录（实时生效 · 默认关闭）。", CONFIG_DIR),
            std::format(L"Exports complete parsed HTML documents from UIToolkit WebView to the {}/html/ directory (live · default Off).", CONFIG_DIR),
            {},
        },
    };
}

struct ConfigCallbacks {
    std::function<void(const std::vector<SettingDefinition>& items)> onSave;
    std::function<void()> onRefresh;
    std::function<void()> onReset;
    std::function<void()> onClose;
    std::function<void()> onDragStart;
    std::function<void(bool active)> onInputFocus;
};

} // namespace ConfigUI
