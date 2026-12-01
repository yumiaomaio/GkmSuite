#pragma once

#include "view/camera/host.hpp"
#include "view/common/morph_icon.hpp"
#include "view/common/utils.hpp"

#include <d2d1_1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace CameraUI {
using Microsoft::WRL::ComPtr;

using AccentTheme = D2dUI::AccentTheme;
using Locale = D2dUI::Locale;

enum class PresetType {
    Macro = 0,
    Slow = 1,
    Normal = 2,
    Fast = 3,
    Custom = 4,
};

struct SpeedPresetSpec {
    PresetType type;
    bool hasSpeed;
    float speed;
};

inline constexpr std::array<SpeedPresetSpec, 5> kSpeedPresets = {{
    {PresetType::Macro,  true,  0.10f},
    {PresetType::Slow,   true,  0.50f},
    {PresetType::Normal, true,  1.00f},
    {PresetType::Fast,   true,  3.00f},
    {PresetType::Custom, false, 0.00f},
}};

struct CameraState {
    CameraHost::TelemetrySnapshot telemetry{};
    float horizontalScale = 1.0f;
    float verticalScale = 1.0f;
    float rotationScale = 1.0f;
    float tiltScale = 1.0f;
    bool noclipEnabled = false;
    AccentTheme theme = AccentTheme::Cyan;
    Locale locale = Locale::Zh;
};

struct CameraCallbacks {
    std::function<void(const CameraHost::ControlCommand& cmd)> onCommand;
    std::function<void()> onSave;
    std::function<void()> onResetAll;
    std::function<void()> onOpenControls;
    std::function<void()> onOpenHud;
    std::function<void()> onClose;
    std::function<void()> onDragStart;
    std::function<void(bool active)> onInputFocus;
};

using CameraThemePalette = D2dUI::AccentPalette;

inline CameraThemePalette GetCameraPalette(AccentTheme theme) {
    return D2dUI::GetPanelAccentPalette(theme);
}

struct CameraStrings {
    std::wstring hudFocal;
    std::wstring hudOpenControlsTooltip;
    std::wstring hudCloseTooltip;
    std::wstring hudToggleScaleTooltip;
    std::wstring ribbonResetFocalTooltip;
    std::wstring cycleGearTooltip;
    std::wstring hudBypassOnTooltip;
    std::wstring hudBypassOffTooltip;

    std::wstring headerTitle;
    std::wstring headerSubtitle;
    std::wstring btnOpenTelemetryTooltip;
    std::wstring closeTooltip;

    std::wstring resetPosXTooltip;
    std::wstring resetPosZTooltip;
    std::wstring resetPitchTooltip;
    std::wstring resetYawTooltip;
    std::wstring resetHeightTooltip;
    std::wstring resetRollTooltip;
    std::wstring resetGroupPosTooltip;
    std::wstring resetGroupRotTooltip;
    std::wstring resetGroupLensTooltip;

    std::wstring noclipSectionTitle;
    std::wstring noclipEnableTitle;
    std::wstring chkNoclipTooltip;

    std::wstring cboPresetsTitle;
    std::array<std::wstring, 5> presetLabels;

    std::wstring sectionAxisTitle;
    std::wstring axisHorizTitle;
    std::wstring axisVertTitle;
    std::wstring axisRotTitle;
    std::wstring axisTiltTitle;

    std::wstring resetHorizTooltip;
    std::wstring resetVertTooltip;
    std::wstring resetRotTooltip;
    std::wstring resetTiltTooltip;
    std::wstring pushGripStage1Tooltip;
    std::wstring pushGripStage2Tooltip;
    std::wstring pushInputTooltip;
    std::wstring axisResetTooltip;

    std::wstring btnResetAll;
    std::wstring btnResetAllTooltip;
    std::wstring btnSave;
    std::wstring btnSaveTooltip;
    std::wstring saveStatusSuccess;
    std::wstring resetStatusSuccess;
};

inline CameraStrings MakeLiveDroneStrings(CameraStrings base, bool isEn) {
    if (isEn) {
        base.ribbonResetFocalTooltip = L"Reset focal length (50mm) & re-anchor to target idol (! / @ to zoom)";
        base.headerTitle = L"Drone Controls";
        base.resetPosXTooltip = L"Re-anchor Drone to target idol front (native stage resets slot X)";
        base.resetPosZTooltip = L"Re-anchor Drone to target idol front (native stage resets slot Z)";
        base.resetPitchTooltip = L"Re-anchor to target idol & reset pitch (native stage resets pitch)";
        base.resetYawTooltip = L"Re-anchor to target idol & reset yaw (native stage resets yaw)";
        base.resetHeightTooltip = L"Re-anchor Drone to target idol front (native stage resets altitude)";
        base.resetRollTooltip = L"Reset roll to 0.0° & re-anchor to idol (Backspace resets roll only)";
        base.resetGroupPosTooltip = L"Re-anchor Drone position to target idol front";
        base.resetGroupRotTooltip = L"Re-anchor to target idol & reset rotation (Pitch, Yaw, Roll)";
        base.resetGroupLensTooltip = L"Reset focal length (50mm) & re-anchor to target idol";
    } else {
        base.ribbonResetFocalTooltip = L"重置焦距 (50mm) 并对齐至目标偶像前方 (! / @ 调焦)";
        base.headerTitle = L"无人机控制";
        base.resetPosXTooltip = L"重锚至目标偶像前方 (原生全景恢复槽位 X)";
        base.resetPosZTooltip = L"重锚至目标偶像前方 (原生全景恢复槽位 Z)";
        base.resetPitchTooltip = L"对齐目标偶像并重置俯仰角 (原生全景恢复初始俯仰)";
        base.resetYawTooltip = L"对齐目标偶像并重置航向角 (原生全景恢复初始航向)";
        base.resetHeightTooltip = L"重锚至目标偶像前方 (原生全景恢复槽位高度)";
        base.resetRollTooltip = L"横滚角归零 0.0° 并对齐偶像 (仅归零快捷键 Backspace)";
        base.resetGroupPosTooltip = L"重锚 Drone 机位至目标偶像前方 (原生全景恢复初始位置)";
        base.resetGroupRotTooltip = L"对齐目标偶像并重置旋转姿态 (俯仰、航向、横滚)";
        base.resetGroupLensTooltip = L"恢复默认焦距 (50mm) 并对齐目标偶像";
    }
    return base;
}

inline const CameraStrings& GetCameraStrings(Locale locale, bool inPhotography = true) {
    static const CameraStrings zh{
        L"LENS",
        L"呼出飞控参数调节面板",
        L"关闭看板 (F8 重新唤出)",
        L"点击切换看板尺寸 (标准 1.0x / 放大 1.25x)",
        L"焦距重置 (恢复 45mm 标准焦距 / 快捷键 ! / @ 调整)",
        L"点击轮流切换档位 (0.10x → 0.50x → 1.00x → 3.00x)",
        L"穿墙模式已开启 (点击关闭 / 快捷键 N)",
        L"标准碰撞模式 (点击开启穿墙 / 快捷键 N)",

        L"相机控制",
        L"F8",
        L"呼出飞行遥测数据看板",
        L"关闭 (Esc)",

        L"重置 X 坐标至初始位置",
        L"重置 Z 坐标至初始位置",
        L"重置俯仰角为水平 0.0°",
        L"重置航向角为场景初始方向",
        L"恢复至初始视线高度",
        L"重置画面横滚倾角为 0.0° (快捷键 Backspace)",
        L"重置空间坐标组 (X, Z, Y 恢复初始位置)",
        L"重置旋转姿态组 (俯仰角、航向角、横滚角回正)",
        L"重置光学镜头组 (恢复 45mm 标准焦距)",

        L"穿墙模式",
        L"启用穿墙飞行 (N)",
        L"开关穿墙模式",

        L"巡航速度档位",
        {L"0.10x 极微距", L"0.50x 慢速运镜", L"1.00x 标准巡航", L"3.00x 快速航拍", L"自定义倍率..."},

        L"各通道分轴灵敏度",
        L"水平平移速度 (WASD)",
        L"垂直升降速度 (↑/↓)",
        L"视线旋转灵敏度 (QE/RF)",
        L"荷兰角倾斜灵敏度 (←/→)",

        L"重置水平倍率为 1.00x",
        L"重置升降倍率为 1.00x",
        L"重置旋转灵敏度为 1.00x",
        L"重置倾斜灵敏度为 1.00x",
        L"按住左右推杆调节 (至 5.00x 松手后可突破)",
        L"二阶段已解锁：按住向右推可突破至 50.00x",
        L"单击直接输入倍率 (Enter 确认 / Esc 取消)",
        L"重置该通道为 1.00x",

        L"恢复默认",
        L"重置所有速度倍率至 1.00x",
        L"保存配置",
        L"保存当前参数配置",
        L"✓ 配置已成功保存",
        L"已恢复默认参数",
    };

    static const CameraStrings en{
        L"LENS",
        L"Open flight controls console",
        L"Close HUD (Press F8 to reopen)",
        L"Click to toggle HUD scale (Standard 1.0x / Large 1.25x)",
        L"Reset Focal Length to 45mm (! / @ to zoom)",
        L"Click to cycle speed gears (0.10x → 0.50x → 1.00x → 3.00x)",
        L"Collision Bypass: ON (Click to toggle / Key N)",
        L"Collision Bypass: OFF (Click to toggle / Key N)",

        L"Camera Controls",
        L"F8",
        L"Open flight telemetry ribbon HUD",
        L"Close (Esc)",

        L"Reset X position to initial scene position",
        L"Reset Z position to initial scene position",
        L"Reset pitch angle to level (0.0°)",
        L"Reset yaw rotation to initial scene facing",
        L"Reset camera altitude to eye level",
        L"Reset roll tilt angle to level (0.0°)",
        L"Reset entire position group (restore initial X, Z, Y)",
        L"Reset entire rotation group (Pitch, Yaw, Roll)",
        L"Reset entire lens group (restore 45mm focal length)",

        L"Collision Bypass",
        L"Enable Noclip Mode (N)",
        L"Toggle noclip collision bypass",

        L"Speed Preset",
        {L"0.10x Macro", L"0.50x Slow", L"1.00x Normal", L"3.00x Fast", L"Custom..."},

        L"Per-Axis Sensitivity",
        L"Horizontal Strafe (WASD)",
        L"Vertical Climb (Altitude ↑/↓)",
        L"Rotation Sensitivity (QE/RF)",
        L"Roll Tilt Sensitivity (←/→)",

        L"Reset horizontal scale to 1.00x",
        L"Reset climb scale to 1.00x",
        L"Reset rotation scale to 1.00x",
        L"Reset roll scale to 1.00x",
        L"Drag left/right to scrub (release at 5.00x to unlock Stage 2)",
        L"Stage 2 unlocked: push right up to 50.00x",
        L"Click to type multiplier (Enter to apply / Esc to cancel)",
        L"Reset axis to 1.00x",

        L"Reset All",
        L"Reset all speed multipliers to 1.00x",
        L"Save",
        L"Save current camera settings",
        L"✓ Settings saved successfully",
        L"Reset to default settings",
    };
    static const CameraStrings liveZh = MakeLiveDroneStrings(zh, false);
    static const CameraStrings liveEn = MakeLiveDroneStrings(en, true);
    if (inPhotography) {
        return locale == Locale::En ? en : zh;
    }
    return locale == Locale::En ? liveEn : liveZh;
}

inline constexpr float kSliderMin = 0.10f;
inline constexpr float kSliderStage1Max = 5.00f;
inline constexpr float kSliderStage2Max = 50.00f;
inline constexpr float kSliderStep = 0.05f;

inline constexpr bool AxisSupportsStage2(int axis) {
    return axis == 0 || axis == 1;
}

inline constexpr float AxisHardMax(int axis) {
    return AxisSupportsStage2(axis) ? kSliderStage2Max : kSliderStage1Max;
}

inline float RoundAxisScale(int axis, float value) {
    if (!std::isfinite(value)) return 1.0f;
    const float maxVal = AxisHardMax(axis);
    const float clamped = std::clamp(value, kSliderMin, maxVal);
    if (clamped <= kSliderStage1Max + 0.001f) {
        return std::clamp(std::round(clamped * 20.0f) / 20.0f, kSliderMin, kSliderStage1Max);
    }
    return std::clamp(std::round(clamped * 100.0f) / 100.0f, kSliderMin, maxVal);
}

inline float RoundScale(float value) {
    return RoundAxisScale(0, value);
}

inline std::wstring FormatPosition(float value) {
    if (!std::isfinite(value) || std::abs(value) < 0.0005f) return L"+0.000";
    wchar_t buf[32]{};
    std::swprintf(buf, 32, L"%lc%.3f", value > 0.0f ? L'+' : L'-', std::abs(value));
    return buf;
}

inline std::wstring FormatRotation(float value) {
    if (!std::isfinite(value) || std::abs(value) < 0.05f) return L"+0.0°";
    wchar_t buf[32]{};
    std::swprintf(buf, 32, L"%lc%.1f°", value > 0.0f ? L'+' : L'-', std::abs(value));
    return buf;
}

inline std::wstring FormatFocal(float focalLength, float fov) {
    if (std::isfinite(focalLength) && focalLength > 0.1f) {
        wchar_t buf[24]{};
        std::swprintf(buf, 24, L"%.0fmm", focalLength);
        return buf;
    }
    if (std::isfinite(fov) && fov > 0.1f) {
        const double rad = static_cast<double>(fov) * 3.14159265358979323846 / 180.0 / 2.0;
        const double computed = 12.0 / std::tan(rad);
        wchar_t buf[24]{};
        std::swprintf(buf, 24, L"%.0fmm", computed);
        return buf;
    }
    return L"--mm";
}

inline std::wstring FormatMultiplier2(float value) {
    wchar_t buf[16]{};
    std::swprintf(buf, 16, L"%.2fx", value);
    return buf;
}

inline std::wstring FormatAxisRate(int axis, float v, bool inPhotography) {
    wchar_t buf[32]{};
    switch (axis) {
    case 0:
        std::swprintf(buf, 32, L"%.2f m/s", (inPhotography ? 1.0f : 2.5f) * v);
        break;
    case 1:
        if (inPhotography) {
            std::swprintf(buf, 32, L"%.0f px/f", 20.0f * v);
        } else {
            std::swprintf(buf, 32, L"%.2f m/s", 2.0f * v);
        }
        break;
    case 2:
        std::swprintf(buf, 32, L"%.0f°/s", (inPhotography ? 40.0f : 75.0f) * v);
        break;
    default:
        std::swprintf(buf, 32, L"%.0f°/s", (inPhotography ? 30.0f : 45.0f) * v);
        break;
    }
    return buf;
}

inline std::wstring FormatScaleNumber(float v) {
    wchar_t buf[24]{};
    std::swprintf(buf, 24, L"%.2f", v);
    return buf;
}

inline PresetType ResolveGearPreset(float h, float v, float r, float tilt) {
    const float rh = std::round(h * 100.0f) / 100.0f;
    const float rv = std::round(v * 100.0f) / 100.0f;
    const float rr = std::round(r * 100.0f) / 100.0f;
    const float rt = std::round(tilt * 100.0f) / 100.0f;
    if (std::abs(rh - rv) > 0.001f || std::abs(rv - rr) > 0.001f || std::abs(rr - rt) > 0.001f) {
        return PresetType::Custom;
    }
    if (std::abs(rh - 0.10f) < 0.01f) return PresetType::Macro;
    if (std::abs(rh - 0.50f) < 0.01f) return PresetType::Slow;
    if (std::abs(rh - 1.00f) < 0.01f) return PresetType::Normal;
    if (std::abs(rh - 3.00f) < 0.01f) return PresetType::Fast;
    return PresetType::Custom;
}

inline float CycleNextGearSpeed(float horizontalScale) {
    constexpr std::array<float, 4> kGears = {0.10f, 0.50f, 1.00f, 3.00f};
    const float cur = std::round(horizontalScale * 100.0f) / 100.0f;
    if (std::abs(cur - 0.10f) < 0.05f) return kGears[1];
    if (std::abs(cur - 0.50f) < 0.05f) return kGears[2];
    if (std::abs(cur - 1.00f) < 0.05f) return kGears[3];
    return kGears[0];
}

inline void DrawSpeedPresetIcon(
    ID2D1DeviceContext* dc,
    ID2D1SolidColorBrush* brush,
    ID2D1StrokeStyle* strokeStyle,
    PresetType preset,
    D2D1_RECT_F box,
    float strokeWidth,
    const CameraThemePalette& pal,
    float alpha = 1.0f)
{
    if (!dc || !brush || alpha <= 0.0f) return;
    const float w = box.right - box.left;
    const float h = box.bottom - box.top;
    const float sx = w / 22.0f;
    const float sy = h / 18.0f;
    auto pt = [&](float vx, float vy) {
        return D2D1::Point2F(box.left + vx * sx, box.top + vy * sy);
    };
    auto withAlpha = [&](D2D1_COLOR_F c) {
        c.a *= alpha;
        return c;
    };
    const float sw = strokeWidth * ((sx + sy) * 0.5f);
    const D2D1_COLOR_F textCol = withAlpha(D2dUI::HexColor(0xF9F9FA));
    const D2D1_COLOR_F orangeCol = withAlpha(D2dUI::HexColor(0xF78E1E));
    const D2D1_COLOR_F outlineCol = withAlpha(D2dUI::HexColor(0x727C89));
    const D2D1_COLOR_F surfaceCol = withAlpha(D2dUI::HexColor(0x25282B));
    const D2D1_COLOR_F accentCol = withAlpha(pal.accent);

    auto drawChevron = [&](float x0, float y0, float x1, float y1, float x2, float y2, D2D1_COLOR_F col) {
        brush->SetColor(col);
        dc->DrawLine(pt(x0, y0), pt(x1, y1), brush, sw, strokeStyle);
        dc->DrawLine(pt(x1, y1), pt(x2, y2), brush, sw, strokeStyle);
    };

    switch (preset) {
    case PresetType::Macro:
        brush->SetColor(textCol);
        dc->DrawLine(pt(7.0f, 5.0f), pt(7.0f, 13.0f), brush, sw, strokeStyle);
        drawChevron(11.0f, 5.5f, 14.5f, 9.0f, 11.0f, 12.5f, accentCol);
        break;
    case PresetType::Slow:
        drawChevron(8.0f, 4.5f, 12.5f, 9.0f, 8.0f, 13.5f, textCol);
        break;
    case PresetType::Normal:
        drawChevron(5.0f, 4.5f, 9.5f, 9.0f, 5.0f, 13.5f, accentCol);
        drawChevron(9.5f, 4.5f, 14.0f, 9.0f, 9.5f, 13.5f, accentCol);
        break;
    case PresetType::Fast:
        drawChevron(3.5f, 4.5f, 7.5f, 9.0f, 3.5f, 13.5f, accentCol);
        drawChevron(7.5f, 4.5f, 11.5f, 9.0f, 7.5f, 13.5f, accentCol);
        drawChevron(11.5f, 4.5f, 15.5f, 9.0f, 11.5f, 13.5f, orangeCol);
        break;
    case PresetType::Custom: {
        brush->SetColor(outlineCol);
        dc->DrawLine(pt(2.5f, 5.5f), pt(15.5f, 5.5f), brush, 1.5f * sy, strokeStyle);
        dc->DrawLine(pt(2.5f, 12.5f), pt(15.5f, 12.5f), brush, 1.5f * sy, strokeStyle);
        const D2D1_ROUNDED_RECT r1{D2D1::RectF(box.left + 5.5f * sx, box.top + 3.0f * sy, box.left + 9.0f * sx, box.top + 8.0f * sy), 1.0f * sx, 1.0f * sy};
        const D2D1_ROUNDED_RECT r2{D2D1::RectF(box.left + 10.5f * sx, box.top + 10.0f * sy, box.left + 14.0f * sx, box.top + 15.0f * sy), 1.0f * sx, 1.0f * sy};
        brush->SetColor(surfaceCol);
        dc->FillRoundedRectangle(r1, brush);
        dc->FillRoundedRectangle(r2, brush);
        brush->SetColor(accentCol);
        dc->DrawRoundedRectangle(r1, brush, 1.4f * sx, strokeStyle);
        dc->DrawRoundedRectangle(r2, brush, 1.4f * sx, strokeStyle);
        break;
    }
    }
}

inline std::string_view SpeedPresetSvgPath(PresetType preset) {
    switch (preset) {
    case PresetType::Macro:  return "M 7,5 L 7,13 M 11,5.5 L 14.5,9 L 11,12.5";
    case PresetType::Slow:   return "M 8,4.5 L 12.5,9 L 8,13.5";
    case PresetType::Normal: return "M 5,4.5 L 9.5,9 L 5,13.5 M 9.5,4.5 L 14,9 L 9.5,13.5";
    case PresetType::Fast:   return "M 3.5,4.5 L 7.5,9 L 3.5,13.5 M 7.5,4.5 L 11.5,9 L 7.5,13.5 M 11.5,4.5 L 15.5,9 L 11.5,13.5";
    case PresetType::Custom: return "M 2.5,5.5 H 15.5 M 5.5,3 H 9 V 8 H 5.5 Z M 2.5,12.5 H 15.5 M 10.5,10 H 14 V 15 H 10.5 Z";
    }
    return "M 5,4.5 L 9.5,9 L 5,13.5 M 9.5,4.5 L 14,9 L 9.5,13.5";
}

class SpeedPresetMorphIcon {
public:
    void PlayEntrance(ID2D1Factory* factory, PresetType preset) {
        if (!factory) return;
        currentPreset_ = preset;
        initialized_ = true;
        morph_.PlayStrokeDraw(factory, SpeedPresetSvgPath(preset), false);
    }

    void SetPreset(ID2D1Factory* factory, PresetType preset) {
        if (!factory) return;
        if (!initialized_) {
            PlayEntrance(factory, preset);
            return;
        }
        if (currentPreset_ == preset) return;
        currentPreset_ = preset;
        morph_.MorphTo(factory, SpeedPresetSvgPath(preset), false);
    }

    bool Step(double dt) {
        return morph_.Step(dt);
    }

    void Draw(
        ID2D1DeviceContext* dc,
        ID2D1Factory* factory,
        ID2D1SolidColorBrush* brush,
        ID2D1StrokeStyle* strokeStyle,
        D2D1_RECT_F box,
        float strokeWidth,
        const CameraThemePalette& pal,
        float alpha = 1.0f) const
    {
        if (!dc || !brush || alpha <= 0.0f) return;
        if (morph_.IsResting() || !factory) {
            DrawSpeedPresetIcon(dc, brush, strokeStyle, currentPreset_, box, strokeWidth, pal, alpha);
            return;
        }

        const float w = box.right - box.left;
        const float h = box.bottom - box.top;
        if (w <= 0.0f || h <= 0.0f) return;

        const float sx = w / 22.0f;
        const float sy = h / 18.0f;
        D2D1_MATRIX_3X2_F prev{};
        dc->GetTransform(&prev);
        dc->SetTransform(
            D2D1::Matrix3x2F::Scale(sx, sy) *
            D2D1::Matrix3x2F::Translation(box.left, box.top) *
            prev);

        auto withAlpha = [&](D2D1_COLOR_F c) {
            c.a *= alpha;
            return c;
        };
        const D2D1_COLOR_F textCol = withAlpha(D2dUI::HexColor(0xF9F9FA));
        const D2D1_COLOR_F orangeCol = withAlpha(D2dUI::HexColor(0xF78E1E));
        const D2D1_COLOR_F outlineCol = withAlpha(D2dUI::HexColor(0x727C89));
        const D2D1_COLOR_F accentCol = withAlpha(pal.accent);

        const size_t total = morph_.SubpathCount();
        for (size_t s = 0; s < total; ++s) {
            auto geo = morph_.BuildSubpathGeometry(factory, s);
            if (!geo) continue;

            const size_t dstIdx = morph_.SubpathDestIndex(s);
            D2D1_COLOR_F col = accentCol;
            float sw = strokeWidth;

            switch (currentPreset_) {
            case PresetType::Macro:
                col = (dstIdx == 0) ? textCol : accentCol;
                break;
            case PresetType::Slow:
                col = textCol;
                break;
            case PresetType::Normal:
                col = accentCol;
                break;
            case PresetType::Fast:
                col = (dstIdx == 2) ? orangeCol : accentCol;
                break;
            case PresetType::Custom:
                if (dstIdx == 0 || dstIdx == 2) {
                    col = outlineCol;
                    sw = 1.5f;
                } else {
                    col = accentCol;
                    sw = 1.4f;
                }
                break;
            }

            brush->SetColor(col);
            dc->DrawGeometry(geo.Get(), brush, sw, strokeStyle);
        }

        dc->SetTransform(prev);
    }

private:
    D2dUI::SvgMorph morph_{};
    PresetType currentPreset_ = PresetType::Normal;
    bool initialized_ = false;
};

using D2dUI::LerpColor;
using D2dUI::EaseOutCubic;
using D2dUI::MeasureWidth;

inline ComPtr<IDWriteTextFormat> MakeCameraFont(
    IDWriteFactory* dw,
    const wchar_t* family,
    float sizeDip,
    DWRITE_FONT_WEIGHT weight,
    DWRITE_TEXT_ALIGNMENT hAlign = DWRITE_TEXT_ALIGNMENT_LEADING,
    DWRITE_PARAGRAPH_ALIGNMENT vAlign = DWRITE_PARAGRAPH_ALIGNMENT_CENTER)
{
    return D2dUI::MakeFont(dw, family, sizeDip, weight, hAlign, vAlign);
}

} // namespace CameraUI
