/**
 * @file controls_view.cpp
 * @brief Direct2D renderer and interaction controller for the Camera Controls console panel.
 *
 * Key Mechanisms:
 * - Layout-2 Per-Axis Controls: Top title + physical rate readout, bottom inline row with
 *   0.10x–5.00x Stage-1 slider, glowing bridge, elastic push-lever numeric input (up to
 *   50.00x on translation axes), and dedicated single-axis reset button.
 * - Release-Gated Stage-2 Overdrive: Prevents accidental high-speed overshoot on fast drags;
 *   only after releasing at 5.00x does the thumb highlight with breathing contraction and
 *   arm Stage-2 overdrive via slider over-pull, push-lever scrub, or direct numeric input.
 */

#include "view/camera/controls_view.hpp"
#include "view/common/svg_path.hpp"

#include <algorithm>
#include <cmath>
#include <cwchar>

namespace CameraUI {
namespace {

constexpr float kCardWidth = 425.0f;
constexpr float kCardLeft = 17.0f;
constexpr float kCardTop = 28.0f;
constexpr float kBreathPeriodSec = 1.45f;
constexpr float kTwoPi = 6.28318530718f;

constexpr char kTelemetryIconD[] = "M 2.5,6.5 L 2.5,11.5 M 6.5,1.5 L 6.5,11.5 M 10.5,4 L 10.5,11.5";
constexpr char kCloseIconD[] = "M 0,0 L 12,12 M 12,0 L 0,12";
constexpr char kChevronD[] = "M 0,0 L 5.5,5.5 L 11,0";
constexpr char kCheckD[] = "M 1,4.8 L 4.5,8.3 L 11,1.5";
constexpr char kResetIconD[] = "M 3,6.5 A 5.2,5.2 0 1 1 4.5,11.8 M 2.2,3.3 L 2.7,6.8 L 6.1,6.1";

float SnapStage2Value(int axis, float val) {
    const float step = (val >= 20.0f) ? 1.0f : ((val >= 5.0f) ? 0.5f : kSliderStep);
    return RoundAxisScale(axis, D2dUI::SnapByStep(val, kSliderMin, AxisHardMax(axis), step));
}

} // namespace

CameraControlsView::CameraControlsView(ID2D1Factory1* d2d, IDWriteFactory* dwrite)
    : d2d_(d2d), dwrite_(dwrite)
{
    cursorArrow_ = LoadCursorW(nullptr, IDC_ARROW);
    cursorSizeWe_ = LoadCursorW(nullptr, IDC_SIZEWE);
    cursorIBeam_ = LoadCursorW(nullptr, IDC_IBEAM);

    EnsureResources();
    toggleSpring_.stiffness = 420.0;
    toggleSpring_.damping = 28.0;
    toggleSpring_.SnapTo(state_.noclipEnabled ? 1.0 : 0.0);

    chevronSpring_.stiffness = 400.0;
    chevronSpring_.damping = 30.0;
    chevronSpring_.SnapTo(0.0);

    comboDropSpring_.stiffness = 420.0;
    comboDropSpring_.damping = 32.0;
    comboDropSpring_.SnapTo(0.0);

    for (auto& ax : axes_) {
        ax.gripSpring.stiffness = 380.0;
        ax.gripSpring.damping = 22.0;
        ax.gripSpring.SnapTo(0.0);
    }

    animOrigin_ = std::chrono::steady_clock::now();
    lastTickTime_ = animOrigin_;
    RebuildLayout();
}

void CameraControlsView::EnsureResources() {
    if (!d2d_ || !dwrite_) return;
    if (!fmtTitle17Semi_) {
        const wchar_t* uiFont = L"Microsoft YaHei UI";
        const wchar_t* segoe = L"Segoe UI";
        const wchar_t* mono = L"Consolas";
        fmtTitle17Semi_ = MakeCameraFont(dwrite_, uiFont, 17.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        fmtBadge11Semi_ = MakeCameraFont(dwrite_, segoe, 11.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtSection12Semi_ = MakeCameraFont(dwrite_, uiFont, 12.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        fmtLabel13_5_ = MakeCameraFont(dwrite_, uiFont, 13.5f, DWRITE_FONT_WEIGHT_NORMAL);
        fmtLabel13Semi_ = MakeCameraFont(dwrite_, uiFont, 13.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        fmtRate11_5_ = MakeCameraFont(dwrite_, mono, 11.5f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_TRAILING);
        fmtCombo13_5Semi_ = MakeCameraFont(dwrite_, uiFont, 13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        fmtPushInput12Semi_ = MakeCameraFont(dwrite_, mono, 12.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_TRAILING);
        fmtPushUnit11_ = MakeCameraFont(dwrite_, segoe, 11.0f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtChevron10Semi_ = MakeCameraFont(dwrite_, segoe, 10.5f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtAction13Semi_ = MakeCameraFont(dwrite_, uiFont, 13.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtAction13_ = MakeCameraFont(dwrite_, uiFont, 13.0f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtToast12Semi_ = MakeCameraFont(dwrite_, uiFont, 12.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtTooltip11_ = MakeCameraFont(dwrite_, uiFont, 11.0f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtMenu12_5_ = MakeCameraFont(dwrite_, uiFont, 12.5f, DWRITE_FONT_WEIGHT_NORMAL);
    }

    if (!geoTelemetry_) {
        geoTelemetry_ = D2dUI::CreateGeometryFromSvgPath(d2d_, kTelemetryIconD);
        geoClose_ = D2dUI::CreateGeometryFromSvgPath(d2d_, kCloseIconD);
        geoChevron_ = D2dUI::CreateGeometryFromSvgPath(d2d_, kChevronD);
        geoCheck_ = D2dUI::CreateGeometryFromSvgPath(d2d_, kCheckD);
        geoReset_ = D2dUI::CreateGeometryFromSvgPath(d2d_, kResetIconD);
        roundStroke_ = D2dUI::MakeRoundStrokeStyle(d2d_);
        trigPresetMorph_.PlayEntrance(
            d2d_, ResolveGearPreset(state_.horizontalScale, state_.verticalScale, state_.rotationScale, state_.tiltScale));
        for (size_t i = 0; i < itemPresetMorphs_.size(); ++i) {
            itemPresetMorphs_[i].PlayEntrance(d2d_, kSpeedPresets[i].type);
        }
    }
}

void CameraControlsView::SetState(const CameraState& next) {
    const float nextH = (draggingSlider_ == 0 || scrubbingAxis_ == 0 || axes_[0].edit.focused)
        ? state_.horizontalScale
        : RoundAxisScale(0, next.horizontalScale);
    const float nextV = (draggingSlider_ == 1 || scrubbingAxis_ == 1 || axes_[1].edit.focused)
        ? state_.verticalScale
        : RoundAxisScale(1, next.verticalScale);
    const float nextR = (draggingSlider_ == 2 || scrubbingAxis_ == 2 || axes_[2].edit.focused)
        ? state_.rotationScale
        : RoundAxisScale(2, next.rotationScale);
    const float nextT = (draggingSlider_ == 3 || scrubbingAxis_ == 3 || axes_[3].edit.focused)
        ? state_.tiltScale
        : RoundAxisScale(3, next.tiltScale);

    const bool changed =
        state_.noclipEnabled != next.noclipEnabled ||
        state_.telemetry.inPhotography != next.telemetry.inPhotography ||
        state_.theme != next.theme ||
        state_.locale != next.locale ||
        std::abs(state_.horizontalScale - nextH) > 0.001f ||
        std::abs(state_.verticalScale - nextV) > 0.001f ||
        std::abs(state_.rotationScale - nextR) > 0.001f ||
        std::abs(state_.tiltScale - nextT) > 0.001f;

    if (!changed) return;

    const bool layoutAffected =
        state_.locale != next.locale ||
        state_.telemetry.inPhotography != next.telemetry.inPhotography;

    const bool prevNoclip = state_.noclipEnabled;
    state_ = next;
    state_.horizontalScale = nextH;
    state_.verticalScale = nextV;
    state_.rotationScale = nextR;
    state_.tiltScale = nextT;

    for (int i = 0; i < 4; ++i) {
        if (draggingSlider_ != i && scrubbingAxis_ != i && !axes_[i].edit.focused) {
            const float val = AxisValue(i);
            axes_[i].edit.text = FormatScaleNumber(val);
            axes_[i].stage2Armed = AxisSupportsStage2(i) && (val >= kSliderStage1Max - 0.005f);
        }
    }

    if (prevNoclip != state_.noclipEnabled) {
        toggleSpring_.AnimateTo(state_.noclipEnabled ? 1.0 : 0.0);
    }
    trigPresetMorph_.SetPreset(
        d2d_, ResolveGearPreset(state_.horizontalScale, state_.verticalScale, state_.rotationScale, state_.tiltScale));
    if (layoutAffected) {
        layoutDirty_ = true;
        RebuildLayout();
        NotifyLayoutChanged();
    }
    RequestRender();
}

void CameraControlsView::TriggerEntrance() {
    trigPresetMorph_.PlayEntrance(
        d2d_, ResolveGearPreset(state_.horizontalScale, state_.verticalScale, state_.rotationScale, state_.tiltScale));
    RequestRender();
}

float CameraControlsView::AxisValue(int axis) const {
    switch (axis) {
    case 0: return state_.horizontalScale;
    case 1: return state_.verticalScale;
    case 2: return state_.rotationScale;
    default: return state_.tiltScale;
    }
}

void CameraControlsView::SetAxisValueRaw(int axis, float value) {
    switch (axis) {
    case 0: state_.horizontalScale = value; break;
    case 1: state_.verticalScale = value; break;
    case 2: state_.rotationScale = value; break;
    default: state_.tiltScale = value; break;
    }
}

void CameraControlsView::RebuildLayout() {
    EnsureResources();
    layoutDirty_ = false;
    hitZones_.clear();

    const auto& str = GetCameraStrings(state_.locale, state_.telemetry.inPhotography);
    constexpr float padX = 18.0f;
    constexpr float padTop = 14.0f;
    const float innerL = kCardLeft + padX;
    const float innerR = kCardLeft + kCardWidth - padX;
    float y = kCardTop + padTop;

    const float headerMidY = y + 18.0f;
    const float titleW = MeasureWidth(dwrite_, fmtTitle17Semi_.Get(), str.headerTitle);
    headerTitleRect_ = D2D1::RectF(innerL, y, innerL + titleW, y + 36.0f);
    const float badgeW = MeasureWidth(dwrite_, fmtBadge11Semi_.Get(), str.headerSubtitle) + 11.0f;
    f8BadgeRect_ = D2D1::RectF(headerTitleRect_.right + 8.0f, headerMidY - 9.0f, headerTitleRect_.right + 8.0f + badgeW, headerMidY + 9.0f);

    const D2D1_RECT_F closeBtnR = D2D1::RectF(innerR - 28.0f, headerMidY - 14.0f, innerR, headerMidY + 14.0f);
    const D2D1_RECT_F telBtnR = D2D1::RectF(closeBtnR.left - 4.0f - 28.0f, headerMidY - 14.0f, closeBtnR.left - 4.0f, headerMidY + 14.0f);

    y += 36.0f + 14.0f;

    const float indentL = innerL + 14.0f;
    const float indentR = innerR - 14.0f;

    if (state_.telemetry.inPhotography) {
        noclipSectionTitleRect_ = D2D1::RectF(innerL, y, innerR, y + 16.0f);
        y += 16.0f + 8.0f;
        noclipEnableLabelRect_ = D2D1::RectF(indentL, y, indentR - 54.0f, y + 32.0f);
        noclipToggleRect_ = D2D1::RectF(indentR - 44.0f, y + 5.0f, indentR, y + 27.0f);
        y += 32.0f + 18.0f;
    } else {
        noclipSectionTitleRect_ = {};
        noclipEnableLabelRect_ = {};
        noclipToggleRect_ = {};
    }

    presetSectionTitleRect_ = D2D1::RectF(innerL, y, innerR, y + 16.0f);
    y += 16.0f + 8.0f;
    comboTriggerRect_ = D2D1::RectF(indentL, y, indentR, y + 40.0f);
    const float dropTop = comboTriggerRect_.bottom + 3.0f;
    constexpr float dropH = 14.0f + 5.0f * 43.0f;
    comboDropdownRect_ = D2D1::RectF(indentL, dropTop, indentR, dropTop + dropH);
    y += 40.0f;

    y += 20.0f;
    axisSectionTitleRect_ = D2D1::RectF(innerL, y, innerR, y + 16.0f);
    y += 16.0f + 12.0f;

    constexpr float resetBtnW = 22.0f;
    constexpr float resetGap = 4.0f;
    constexpr float pushBoxW = 116.0f;
    constexpr float pushBoxH = 26.0f;
    constexpr float bridgeW = 12.0f;
    constexpr float gripW = 26.0f;
    constexpr float unitW = 12.0f;

    for (int i = 0; i < 4; ++i) {
        auto& rt = axes_[i];
        constexpr float rateColW = 74.0f;
        rt.titleRect = D2D1::RectF(indentL, y, indentR - rateColW - 8.0f, y + 18.0f);
        rt.rateRect = D2D1::RectF(indentR - rateColW, y, indentR, y + 18.0f);
        y += 18.0f + 4.0f;

        const float rowTop = y;
        const float rowBot = y + 28.0f;
        const float rowMidY = (rowTop + rowBot) * 0.5f;

        rt.resetBtnRect = D2D1::RectF(indentR - resetBtnW, rowMidY - 11.0f, indentR, rowMidY + 11.0f);
        const float pushR = rt.resetBtnRect.left - resetGap;
        const float pushL = pushR - pushBoxW;
        rt.pushBoxRect = D2D1::RectF(pushL, rowMidY - pushBoxH * 0.5f, pushR, rowMidY + pushBoxH * 0.5f);
        rt.gripRect = D2D1::RectF(pushL + 2.0f, rt.pushBoxRect.top + 3.0f, pushL + 2.0f + gripW, rt.pushBoxRect.bottom - 3.0f);
        rt.unitRect = D2D1::RectF(pushR - unitW - 4.0f, rt.pushBoxRect.top, pushR - 4.0f, rt.pushBoxRect.bottom);
        rt.inputRect = D2D1::RectF(rt.gripRect.right + 4.0f, rt.pushBoxRect.top + 1.0f, rt.unitRect.left, rt.pushBoxRect.bottom - 1.0f);

        rt.bridgeRect = D2D1::RectF(pushL - bridgeW, rowTop, pushL, rowBot);
        rt.sliderRect = D2D1::RectF(indentL, rowTop, rt.bridgeRect.left, rowBot);

        if (!rt.edit.focused) {
            rt.edit.text = FormatScaleNumber(AxisValue(i));
        }

        y = rowBot + (i < 3 ? 12.0f : 4.0f);
    }

    y += 22.0f;
    constexpr float btnsTotalW = 138.0f + 12.0f + 138.0f;
    const float btnsLeft = kCardLeft + (kCardWidth - btnsTotalW) * 0.5f;
    saveBtnRect_ = D2D1::RectF(btnsLeft, y, btnsLeft + 138.0f, y + 34.0f);
    resetAllBtnRect_ = D2D1::RectF(btnsLeft + 150.0f, y, btnsLeft + 288.0f, y + 34.0f);
    y += 34.0f + 6.0f + 14.0f;

    cardRect_ = D2D1::RectF(kCardLeft, kCardTop, kCardLeft + kCardWidth, y);

    // Hit test order: topmost overlays first.
    if (contextMenu_.visible) {
        hitZones_.push_back({ControlId::ContextCloseItem, contextMenu_.itemRect, -1, L"", false});
    }
    if (comboOpen_) {
        float iy = comboDropdownRect_.top + 7.0f;
        for (int i = 0; i < 5; ++i) {
            const D2D1_RECT_F itemR = D2D1::RectF(comboDropdownRect_.left + 7.0f, iy + 1.5f, comboDropdownRect_.right - 7.0f, iy + 41.5f);
            hitZones_.push_back({ControlId::ComboItem, itemR, i, L"", false});
            iy += 43.0f;
        }
    }

    hitZones_.push_back({ControlId::TelemetryBtn, telBtnR, -1, str.btnOpenTelemetryTooltip, true});
    hitZones_.push_back({ControlId::CloseBtn, closeBtnR, -1, str.closeTooltip, true});
    if (state_.telemetry.inPhotography) {
        hitZones_.push_back({ControlId::NoclipToggle, noclipToggleRect_, -1, str.chkNoclipTooltip, false});
    }
    hitZones_.push_back({ControlId::ComboTrigger, comboTriggerRect_, -1, L"", false});

    const std::array resetTips = {
        str.resetHorizTooltip,
        str.resetVertTooltip,
        str.resetRotTooltip,
        str.resetTiltTooltip,
    };

    for (int i = 0; i < 4; ++i) {
        const auto& rt = axes_[i];
        hitZones_.push_back({ControlId::PushGrip, rt.gripRect, i, L"", false});
        hitZones_.push_back({ControlId::PushInput, D2D1::RectF(rt.gripRect.right, rt.pushBoxRect.top, rt.pushBoxRect.right, rt.pushBoxRect.bottom), i, str.pushInputTooltip, false});
        hitZones_.push_back({ControlId::ResetAxisBtn, rt.resetBtnRect, i, resetTips[i], false});
        hitZones_.push_back({ControlId::SliderTrack, rt.sliderRect, i, L"", false});
    }

    hitZones_.push_back({ControlId::SaveBtn, saveBtnRect_, -1, str.btnSaveTooltip, false});
    hitZones_.push_back({ControlId::ResetAllBtn, resetAllBtnRect_, -1, str.btnResetAllTooltip, false});
    hitZones_.push_back({ControlId::CardDrag, cardRect_, -1, L"", false});
}

void CameraControlsView::DrawAxisRow(
    ID2D1DeviceContext* dc,
    ID2D1SolidColorBrush* br,
    int axis,
    const CameraThemePalette& pal,
    const CameraStrings& str,
    float breathPhase,
    std::chrono::steady_clock::time_point now) const
{
    const std::array sliderLabels = {
        str.axisHorizTitle, str.axisVertTitle, str.axisRotTitle, str.axisTiltTitle
    };
    const auto& rt = axes_[axis];
    const float val = AxisValue(axis);
    const bool canStage2 = AxisSupportsStage2(axis);
    const bool isOverdrive = canStage2 && (val > kSliderStage1Max + 0.005f);
    const bool isArmedAtMax = canStage2 && rt.stage2Armed && !isOverdrive && (val >= kSliderStage1Max - 0.005f);
    const D2D1_COLOR_F overdriveCol = D2dUI::HexColor(0xF5B32B);

    // Top row: title + physical rate readout
    br->SetColor(D2dUI::HexColor(0xF9F9FA));
    dc->DrawText(sliderLabels[axis].c_str(), static_cast<UINT32>(sliderLabels[axis].size()), fmtLabel13Semi_.Get(), rt.titleRect, br);

    const std::wstring rateText = FormatAxisRate(axis, val, state_.telemetry.inPhotography);
    br->SetColor(isOverdrive ? overdriveCol : D2dUI::HexColor(0x8F96A0));
    dc->DrawText(rateText.c_str(), static_cast<UINT32>(rateText.size()), fmtRate11_5_.Get(), rt.rateRect, br);

    // Slider track + fill
    const float scy = (rt.sliderRect.top + rt.sliderRect.bottom) * 0.5f;
    const float trackL = rt.sliderRect.left + 4.5f;
    const float trackR = rt.sliderRect.right - 4.5f;
    const float usable = std::max(1.0f, (rt.sliderRect.right - rt.sliderRect.left) - 26.0f);
    const float ratio = std::clamp((val - kSliderMin) / (kSliderStage1Max - kSliderMin), 0.0f, 1.0f);
    const float thumbCx = rt.sliderRect.left + 13.0f + usable * ratio;

    br->SetColor(D2dUI::HexColor(0x7D8287));
    dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(trackL, scy - 2.5f, trackR, scy + 2.5f), 2.5f, 2.5f), br);

    if (isOverdrive) {
        const D2D1_GRADIENT_STOP stops[] = {
            {0.0f, pal.accent},
            {1.0f, overdriveCol},
        };
        if (auto grad = D2dUI::MakeLinearGradient(dc, D2D1::Point2F(trackL, scy), D2D1::Point2F(thumbCx, scy), stops, 2)) {
            dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(trackL, scy - 2.5f, thumbCx, scy + 2.5f), 2.5f, 2.5f), grad.Get());
        } else {
            br->SetColor(overdriveCol);
            dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(trackL, scy - 2.5f, thumbCx, scy + 2.5f), 2.5f, 2.5f), br);
        }
    } else {
        br->SetColor(pal.accent);
        dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(trackL, scy - 2.5f, thumbCx, scy + 2.5f), 2.5f, 2.5f), br);
    }

    // Thumb with Stage-1 max release-gated breathing contraction / Overdrive pulse
    if (isArmedAtMax || isOverdrive) {
        const D2D1_COLOR_F glowBase = isOverdrive ? overdriveCol : pal.accent;
        D2D1_COLOR_F haloCol = glowBase;
        haloCol.a = 0.22f + 0.14f * breathPhase;
        br->SetColor(haloCol);
        const float haloR = 14.5f + breathPhase * 3.5f;
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(thumbCx, scy), haloR, haloR), br);

        const float outerScale = 1.0f - breathPhase * 0.14f;
        const float innerScale = 1.06f - breathPhase * 0.32f;
        const float outerR = (draggingSlider_ == axis ? 14.0f : 13.0f) * outerScale;
        const float innerR = 7.0f * innerScale;

        br->SetColor(isOverdrive ? D2dUI::HexColor(0x4D412C) : D2dUI::HexColor(0x3B494E));
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(thumbCx, scy), outerR, outerR), br);
        br->SetColor(glowBase);
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(thumbCx, scy), innerR, innerR), br);
    } else {
        const float outerR = (draggingSlider_ == axis) ? 14.0f : 13.0f;
        br->SetColor(D2dUI::HexColor(0x454E52));
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(thumbCx, scy), outerR, outerR), br);
        br->SetColor(pal.accent);
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(thumbCx, scy), outerR - 6.0f, outerR - 6.0f), br);
    }

    // Glowing bridge linking Slider -> PushBox when armed or in overdrive
    if (isArmedAtMax || isOverdrive) {
        const float bridgeCy = (rt.bridgeRect.top + rt.bridgeRect.bottom) * 0.5f;
        D2D1_COLOR_F lineCol = isOverdrive ? overdriveCol : pal.accent;
        lineCol.a = isOverdrive ? 0.65f : (0.35f + 0.35f * breathPhase);
        br->SetColor(lineCol);
        dc->DrawLine(
            D2D1::Point2F(rt.bridgeRect.left, bridgeCy),
            D2D1::Point2F(rt.bridgeRect.right, bridgeCy),
            br, 1.5f);
    }

    // Push-Lever Input Box
    const bool boxActive = rt.edit.focused || rt.scrubbing;
    const bool boxHovered = ((hoverId_ == ControlId::PushGrip || hoverId_ == ControlId::PushInput) && hoverItemIndex_ == axis);
    br->SetColor(boxActive ? D2dUI::HexColor(0x22262B) : D2dUI::HexColor(0x1C1F22));
    dc->FillRoundedRectangle(D2D1::RoundedRect(rt.pushBoxRect, 7.0f, 7.0f), br);

    // Subtle Stage-2 internal log progress bar inside PushBox
    if (isOverdrive) {
        const float logRatio = std::clamp(
            std::log(val / kSliderStage1Max) / std::log(kSliderStage2Max / kSliderStage1Max),
            0.04f, 1.0f);
        const D2D1_RECT_F clipInner = D2D1::RectF(
            rt.pushBoxRect.left + 1.2f, rt.pushBoxRect.top + 1.2f,
            rt.pushBoxRect.right - 1.2f, rt.pushBoxRect.bottom - 1.2f);
        dc->PushAxisAlignedClip(clipInner, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        const float fillR = clipInner.left + (clipInner.right - clipInner.left) * logRatio;
        D2D1_COLOR_F fillCol = overdriveCol;
        fillCol.a = 0.22f;
        br->SetColor(fillCol);
        dc->FillRectangle(D2D1::RectF(clipInner.left, clipInner.top, fillR, clipInner.bottom), br);
        D2D1_COLOR_F edgeCol = overdriveCol;
        edgeCol.a = 0.55f;
        br->SetColor(edgeCol);
        dc->DrawLine(D2D1::Point2F(fillR, clipInner.top), D2D1::Point2F(fillR, clipInner.bottom), br, 1.0f);
        dc->PopAxisAlignedClip();
    }

    D2D1_COLOR_F boxBorder = D2dUI::HexColor(0x596169);
    if (isOverdrive) {
        boxBorder = overdriveCol;
    } else if (boxActive) {
        boxBorder = pal.accent;
    } else if (isArmedAtMax) {
        boxBorder = pal.accent;
        boxBorder.a = 0.65f + 0.35f * breathPhase;
    } else if (boxHovered) {
        boxBorder = D2dUI::HexColor(0x85909B);
    }
    br->SetColor(boxBorder);
    dc->DrawRoundedRectangle(D2D1::RoundedRect(rt.pushBoxRect, 7.0f, 7.0f), br, 1.2f);

    // Elastic inset scrub grip
    const D2D1_RECT_F clipBox = D2D1::RectF(
        rt.pushBoxRect.left + 1.2f, rt.pushBoxRect.top + 1.2f,
        rt.pushBoxRect.right - 1.2f, rt.pushBoxRect.bottom - 1.2f);
    dc->PushAxisAlignedClip(clipBox, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    {
        D2D1_MATRIX_3X2_F prev{};
        dc->GetTransform(&prev);

        const float springOffset = static_cast<float>(rt.gripSpring.x);
        const float norm = std::clamp(std::abs(springOffset) / 6.0f, 0.0f, 1.0f);
        const float scaleX = 1.0f - norm * 0.075f;
        const float scaleY = 1.0f + norm * 0.055f;
        const float originX = (springOffset >= 0.0f) ? rt.gripRect.right : rt.gripRect.left;
        const float originY = (rt.gripRect.top + rt.gripRect.bottom) * 0.5f;

        dc->SetTransform(
            D2D1::Matrix3x2F::Scale(scaleX, scaleY, D2D1::Point2F(originX, originY)) *
            D2D1::Matrix3x2F::Translation(springOffset, 0.0f) *
            prev);

        const bool gripHov = (hoverId_ == ControlId::PushGrip && hoverItemIndex_ == axis);
        D2D1_COLOR_F gripBg = D2dUI::RgbaColor(128, 128, 128, 0.14f);
        if (rt.scrubbing) {
            gripBg = isOverdrive ? D2dUI::HexColor(0xF5B32B, 0.25f) : pal.accentSubtle;
        } else if (isOverdrive) {
            gripBg = D2dUI::HexColor(0xF5B32B, 0.14f);
        } else if (isArmedAtMax) {
            gripBg = pal.accentSubtle;
            gripBg.a *= (0.7f + 0.5f * breathPhase);
        } else if (gripHov) {
            gripBg = D2dUI::HexColor(0x2E343B);
        }
        br->SetColor(gripBg);
        dc->FillRoundedRectangle(D2D1::RoundedRect(rt.gripRect, 5.0f, 5.0f), br);

        D2D1_COLOR_F gripFg = D2dUI::HexColor(0x8F96A0);
        if (isOverdrive) gripFg = overdriveCol;
        else if (rt.scrubbing || isArmedAtMax || gripHov) gripFg = pal.accent;
        br->SetColor(gripFg);

        const float gx = (rt.gripRect.left + rt.gripRect.right) * 0.5f;
        const float gy = (rt.gripRect.top + rt.gripRect.bottom) * 0.5f;
        dc->DrawLine(D2D1::Point2F(gx - 2.0f, gy - 4.0f), D2D1::Point2F(gx - 2.0f, gy + 4.0f), br, 1.3f, roundStroke_.Get());
        dc->DrawLine(D2D1::Point2F(gx + 2.0f, gy - 4.0f), D2D1::Point2F(gx + 2.0f, gy + 4.0f), br, 1.3f, roundStroke_.Get());

        if (rt.scrubbing && rt.pushDir != 0) {
            const wchar_t* sym = (rt.pushDir < 0) ? L"‹" : L"›";
            const D2D1_RECT_F chevR = (rt.pushDir < 0)
                ? D2D1::RectF(rt.gripRect.left + 1.0f, rt.gripRect.top, rt.gripRect.left + 8.0f, rt.gripRect.bottom)
                : D2D1::RectF(rt.gripRect.right - 8.0f, rt.gripRect.top, rt.gripRect.right - 1.0f, rt.gripRect.bottom);
            dc->DrawText(sym, 1, fmtChevron10Semi_.Get(), chevR, br);
        }

        dc->SetTransform(prev);
    }
    dc->PopAxisAlignedClip();

    // Numeric text edit + "x" suffix
    const std::wstring dispText = rt.edit.focused ? rt.edit.text : FormatScaleNumber(val);
    const D2D1_COLOR_F numCol = (isOverdrive && !rt.edit.focused) ? overdriveCol : D2dUI::HexColor(0xF9F9FA);
    D2dUI::DrawTextEditContents(
        dc, dwrite_, fmtPushInput12Semi_.Get(), br, rt.edit, dispText, rt.inputRect, pal.accent, 1.0f, now, 4.0f, numCol);

    br->SetColor(D2dUI::HexColor(0x7D8691));
    dc->DrawText(L"x", 1, fmtPushUnit11_.Get(), rt.unitRect, br);

    // Independent Reset button
    const bool isDirty = std::abs(val - 1.0f) > 0.001f;
    const bool resetHov = (hoverId_ == ControlId::ResetAxisBtn && hoverItemIndex_ == axis);
    const bool resetPrs = (pressedId_ == ControlId::ResetAxisBtn && pressedItemIndex_ == axis);
    if (resetPrs || resetHov) {
        br->SetColor(resetPrs ? D2dUI::HexColor(0x202326) : D2dUI::HexColor(0x292D32));
        dc->FillRoundedRectangle(D2D1::RoundedRect(rt.resetBtnRect, 5.0f, 5.0f), br);
        br->SetColor(pal.accent);
        dc->DrawRoundedRectangle(D2D1::RoundedRect(rt.resetBtnRect, 5.0f, 5.0f), br, 1.0f);
    } else if (isDirty) {
        br->SetColor(D2dUI::RgbaColor(255, 255, 255, 0.06f));
        dc->FillRoundedRectangle(D2D1::RoundedRect(rt.resetBtnRect, 5.0f, 5.0f), br);
        br->SetColor(D2dUI::RgbaColor(255, 255, 255, 0.14f));
        dc->DrawRoundedRectangle(D2D1::RoundedRect(rt.resetBtnRect, 5.0f, 5.0f), br, 1.0f);
    }

    if (geoReset_) {
        D2D1_MATRIX_3X2_F prev{};
        dc->GetTransform(&prev);
        const float cx = (rt.resetBtnRect.left + rt.resetBtnRect.right) * 0.5f;
        const float cy = (rt.resetBtnRect.top + rt.resetBtnRect.bottom) * 0.5f;
        constexpr float sc = 12.0f / 16.0f;
        dc->SetTransform(
            D2D1::Matrix3x2F::Scale(sc, sc) *
            D2D1::Matrix3x2F::Translation(cx - 6.0f, cy - 6.0f) *
            prev);
        br->SetColor(resetHov || resetPrs
            ? pal.accent
            : (isDirty ? D2dUI::HexColor(0xCFD1D4) : D2dUI::HexColor(0x666E78)));
        dc->DrawGeometry(geoReset_.Get(), br, 1.6f / sc, roundStroke_.Get());
        dc->SetTransform(prev);
    }
}

bool CameraControlsView::Render(ID2D1DeviceContext* dc, D2D1_SIZE_F) {
    EnsureResources();
    if (layoutDirty_) {
        RebuildLayout();
    }

    const auto now = std::chrono::steady_clock::now();
    if (!tickInitialized_) {
        tickInitialized_ = true;
        lastTickTime_ = now;
        animOrigin_ = now;
    }
    const double dt = std::clamp(std::chrono::duration<double>(now - lastTickTime_).count(), 0.001, 0.05);
    lastTickTime_ = now;

    toggleSpring_.Step(dt);
    chevronSpring_.Step(dt);
    comboDropSpring_.Step(dt);
    for (auto& ax : axes_) {
        ax.gripSpring.Step(dt);
    }

    // Continuous rate-based push-lever motion while scrubbing
    if (scrubbingAxis_ >= 0 && scrubbingAxis_ < 4) {
        auto& rt = axes_[scrubbingAxis_];
        const float dx = rt.currentDragX - rt.dragStartX;
        if (std::abs(dx) > 6.0f) {
            const float sign = (dx > 0.0f) ? 1.0f : -1.0f;
            const float mag = std::pow((std::abs(dx) - 6.0f) / 22.0f, 1.35f);
            const double cur = rt.accumValue;
            const double ratePerSec = (cur >= 10.0) ? 18.0 : ((cur >= 5.0) ? 7.0 : 2.0);
            double next = cur + static_cast<double>(sign) * static_cast<double>(mag) * ratePerSec * dt;
            next = std::clamp(next, static_cast<double>(kSliderMin), static_cast<double>(AxisHardMax(scrubbingAxis_)));
            if (sign > 0.0f && !scrubPressArmed_ && AxisSupportsStage2(scrubbingAxis_)) {
                next = std::min(next, static_cast<double>(kSliderStage1Max));
            }
            rt.accumValue = next;
            if (next < static_cast<double>(kSliderStage1Max) - 0.005) {
                rt.stage2Armed = false;
                scrubPressArmed_ = false;
            }
            const float snapped = (next <= static_cast<double>(kSliderStage1Max) + 0.001)
                ? RoundAxisScale(scrubbingAxis_, static_cast<float>(next))
                : static_cast<float>(std::round(next * 100.0) / 100.0);
            ApplyAxisScale(scrubbingAxis_, snapped, false);
            rt.edit.text = FormatScaleNumber(AxisValue(scrubbingAxis_));
        }
    }

    const bool trigPresetAnim = trigPresetMorph_.Step(dt);
    bool itemPresetAnim = false;
    for (auto& m : itemPresetMorphs_) {
        itemPresetAnim = m.Step(dt) || itemPresetAnim;
    }

    const float elapsedSec = D2dUI::ElapsedMs(animOrigin_, now) / 1000.0f;
    const float breathPhase = 0.5f - 0.5f * std::cos(elapsedSec * kTwoPi / kBreathPeriodSec);

    const auto pal = GetCameraPalette(state_.theme);
    const auto& str = GetCameraStrings(state_.locale, state_.telemetry.inPhotography);
    auto* br = brushCache_.Get(dc, D2dUI::HexColor(0xFFFFFF));
    if (!br) return false;

    D2dUI::DrawCardShell(dc, br, cardRect_);

    br->SetColor(D2dUI::HexColor(0xF9F9FA));
    dc->DrawText(str.headerTitle.c_str(), static_cast<UINT32>(str.headerTitle.size()), fmtTitle17Semi_.Get(), headerTitleRect_, br);

    br->SetColor(D2dUI::RgbaColor(255, 255, 255, 0.145f));
    dc->FillRoundedRectangle(D2D1::RoundedRect(f8BadgeRect_, 4.0f, 4.0f), br);
    br->SetColor(D2dUI::HexColor(0xCFD1D4));
    dc->DrawText(str.headerSubtitle.c_str(), static_cast<UINT32>(str.headerSubtitle.size()), fmtBadge11Semi_.Get(), f8BadgeRect_, br);

    for (const auto& z : hitZones_) {
        if (z.id != ControlId::TelemetryBtn && z.id != ControlId::CloseBtn) continue;
        const bool hov = (hoverId_ == z.id);
        const bool prs = (pressedId_ == z.id);
        if (prs || hov) {
            br->SetColor(D2dUI::RgbaColor(255, 255, 255, prs ? 0.208f : 0.125f));
            dc->FillRoundedRectangle(D2D1::RoundedRect(z.rect, 5.0f, 5.0f), br);
        }
        ID2D1Geometry* geo = (z.id == ControlId::TelemetryBtn) ? geoTelemetry_.Get() : geoClose_.Get();
        if (geo) {
            D2D1_MATRIX_3X2_F prev{};
            dc->GetTransform(&prev);
            const float cx = (z.rect.left + z.rect.right) * 0.5f;
            const float cy = (z.rect.top + z.rect.bottom) * 0.5f;
            const float off = (z.id == ControlId::TelemetryBtn) ? 6.5f : 6.0f;
            dc->SetTransform(D2D1::Matrix3x2F::Translation(cx - off, cy - off) * prev);
            br->SetColor(D2dUI::HexColor(0xF9F9FA));
            dc->DrawGeometry(geo, br, (z.id == ControlId::TelemetryBtn) ? 2.0f : 1.5f, roundStroke_.Get());
            dc->SetTransform(prev);
        }
    }

    if (state_.telemetry.inPhotography) {
        br->SetColor(D2dUI::HexColor(0x9AA2AB));
        dc->DrawText(str.noclipSectionTitle.c_str(), static_cast<UINT32>(str.noclipSectionTitle.size()), fmtSection12Semi_.Get(), noclipSectionTitleRect_, br);
        br->SetColor(D2dUI::HexColor(0xF9F9FA));
        dc->DrawText(str.noclipEnableTitle.c_str(), static_cast<UINT32>(str.noclipEnableTitle.size()), fmtLabel13_5_.Get(), noclipEnableLabelRect_, br);

        D2dUI::DrawToggleSwitch(
            dc, br, noclipToggleRect_, toggleSpring_.x,
            hoverId_ == ControlId::NoclipToggle, pressedId_ == ControlId::NoclipToggle);
    }

    br->SetColor(D2dUI::HexColor(0x9AA2AB));
    dc->DrawText(str.cboPresetsTitle.c_str(), static_cast<UINT32>(str.cboPresetsTitle.size()), fmtSection12Semi_.Get(), presetSectionTitleRect_, br);

    const PresetType preset = ResolveGearPreset(state_.horizontalScale, state_.verticalScale, state_.rotationScale, state_.tiltScale);
    const int selIdx = static_cast<int>(preset);
    const D2D1_COLOR_F comboBorder = comboOpen_
        ? pal.accent
        : ((hoverId_ == ControlId::ComboTrigger) ? D2dUI::HexColor(0x9AA2AB) : D2dUI::HexColor(0x727C89));
    br->SetColor(comboBorder);
    dc->DrawRoundedRectangle(D2D1::RoundedRect(comboTriggerRect_, 12.0f, 12.0f), br, 1.8f);

    const float trigMidY = (comboTriggerRect_.top + comboTriggerRect_.bottom) * 0.5f;
    const D2D1_RECT_F trigIconR = D2D1::RectF(comboTriggerRect_.left + 14.0f, trigMidY - 9.0f, comboTriggerRect_.left + 36.0f, trigMidY + 9.0f);
    trigPresetMorph_.Draw(dc, d2d_, br, roundStroke_.Get(), trigIconR, 1.8f, pal, 1.0f);

    br->SetColor(D2dUI::HexColor(0xF9F9FA));
    const std::wstring& selLabel = str.presetLabels[std::clamp(selIdx, 0, 4)];
    dc->DrawText(selLabel.c_str(), static_cast<UINT32>(selLabel.size()), fmtCombo13_5Semi_.Get(),
        D2D1::RectF(comboTriggerRect_.left + 46.0f, comboTriggerRect_.top, comboTriggerRect_.right - 34.0f, comboTriggerRect_.bottom), br);

    if (geoChevron_) {
        const float chevCx = comboTriggerRect_.right - 16.0f - 5.5f;
        const float chevCy = trigMidY;
        const float rotDeg = static_cast<float>(std::clamp(chevronSpring_.x, 0.0, 1.0)) * 180.0f;
        D2D1_MATRIX_3X2_F prev{};
        dc->GetTransform(&prev);
        dc->SetTransform(
            D2D1::Matrix3x2F::Translation(chevCx - 5.5f, chevCy - 2.75f) *
            D2D1::Matrix3x2F::Rotation(rotDeg, D2D1::Point2F(chevCx, chevCy)) *
            prev);
        br->SetColor(D2dUI::HexColor(0xCFD1D4));
        dc->DrawGeometry(geoChevron_.Get(), br, 1.7f, roundStroke_.Get());
        dc->SetTransform(prev);
    }

    br->SetColor(D2dUI::HexColor(0x9AA2AB));
    dc->DrawText(str.sectionAxisTitle.c_str(), static_cast<UINT32>(str.sectionAxisTitle.size()), fmtSection12Semi_.Get(), axisSectionTitleRect_, br);

    for (int i = 0; i < 4; ++i) {
        DrawAxisRow(dc, br, i, pal, str, breathPhase, now);
    }

    D2dUI::DrawActionButtons(
        dc, br, fmtAction13Semi_.Get(), fmtAction13_.Get(),
        saveBtnRect_, resetAllBtnRect_, str.btnSave, str.btnResetAll,
        hoverId_ == ControlId::SaveBtn, pressedId_ == ControlId::SaveBtn,
        hoverId_ == ControlId::ResetAllBtn, pressedId_ == ControlId::ResetAllBtn,
        pal.accent);

    const float dropT = static_cast<float>(std::clamp(comboDropSpring_.x, 0.0, 1.0));
    if (comboOpen_ || dropT > 0.02f) {
        const float op = dropT;
        const float slideY = (1.0f - dropT) * -4.0f;
        D2D1_RECT_F dr = comboDropdownRect_;
        dr.top += slideY;
        dr.bottom += slideY;

        br->SetColor(D2dUI::RgbaColor(0, 0, 0, 0.35f * op));
        dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(dr.left + 1.0f, dr.top + 4.0f, dr.right + 1.0f, dr.bottom + 4.0f), 12.0f, 12.0f), br);
        br->SetColor(D2dUI::HexColor(0x25282B, op));
        dc->FillRoundedRectangle(D2D1::RoundedRect(dr, 12.0f, 12.0f), br);
        br->SetColor(D2dUI::HexColor(0x727C89, op));
        dc->DrawRoundedRectangle(D2D1::RoundedRect(dr, 12.0f, 12.0f), br, 1.8f);

        float iy = dr.top + 7.0f;
        for (int i = 0; i < 5; ++i) {
            const D2D1_RECT_F itemR = D2D1::RectF(dr.left + 7.0f, iy + 1.5f, dr.right - 7.0f, iy + 41.5f);
            const bool isSel = (i == selIdx);
            const bool isHov = (hoverId_ == ControlId::ComboItem && hoverItemIndex_ == i);
            if (isSel && isHov) {
                br->SetColor(D2dUI::HexColor(0x41484E, op));
                dc->FillRoundedRectangle(D2D1::RoundedRect(itemR, 9.0f, 9.0f), br);
            } else if (isSel) {
                br->SetColor(D2dUI::HexColor(0x383F45, op));
                dc->FillRoundedRectangle(D2D1::RoundedRect(itemR, 9.0f, 9.0f), br);
            } else if (isHov) {
                br->SetColor(D2dUI::HexColor(0x33393E, op));
                dc->FillRoundedRectangle(D2D1::RoundedRect(itemR, 9.0f, 9.0f), br);
            }

            const float imidY = (itemR.top + itemR.bottom) * 0.5f;
            const D2D1_RECT_F iconBox = D2D1::RectF(itemR.left + 10.0f, imidY - 9.0f, itemR.left + 32.0f, imidY + 9.0f);
            itemPresetMorphs_[i].Draw(dc, d2d_, br, roundStroke_.Get(), iconBox, 1.8f, pal, op);

            br->SetColor(D2dUI::HexColor(0xF9F9FA, op));
            dc->DrawText(str.presetLabels[i].c_str(), static_cast<UINT32>(str.presetLabels[i].size()), fmtCombo13_5Semi_.Get(),
                D2D1::RectF(itemR.left + 42.0f, itemR.top, itemR.right - 34.0f, itemR.bottom), br);

            if (isSel && geoCheck_) {
                D2D1_MATRIX_3X2_F prev{};
                dc->GetTransform(&prev);
                dc->SetTransform(D2D1::Matrix3x2F::Translation(itemR.right - 22.0f, imidY - 4.75f) * prev);
                br->SetColor(D2dUI::HexColor(0x6BCDD3, op));
                if (state_.theme == AccentTheme::Orange) br->SetColor(D2dUI::HexColor(0xF78E1E, op));
                dc->DrawGeometry(geoCheck_.Get(), br, 1.9f, roundStroke_.Get());
                dc->SetTransform(prev);
            }
            iy += 43.0f;
        }
    }

    const bool toastAnim = toast_.StepAndDraw(dc, dwrite_, fmtToast12Semi_.Get(), br, cardRect_, now);
    contextMenu_.Draw(dc, br, fmtMenu12_5_.Get(), str.closeTooltip, hoverId_ == ControlId::ContextCloseItem);
    const bool tipAnim = tooltip_.StepAndDraw(dc, dwrite_, fmtTooltip11_.Get(), br, kCanvasWidth, now);

    const bool toggleAnim = std::abs(toggleSpring_.x - toggleSpring_.target) > 0.001 || std::abs(toggleSpring_.v) > 0.02;
    const bool chevAnim = std::abs(chevronSpring_.x - chevronSpring_.target) > 0.001 || std::abs(chevronSpring_.v) > 0.02;
    const bool dropAnim = std::abs(comboDropSpring_.x - comboDropSpring_.target) > 0.001 || std::abs(comboDropSpring_.v) > 0.02;
    bool axisAnim = (scrubbingAxis_ >= 0);
    for (int i = 0; i < 4; ++i) {
        const auto& rt = axes_[i];
        const float val = AxisValue(i);
        const bool stage2Pulse = AxisSupportsStage2(i) && (rt.stage2Armed || val > kSliderStage1Max + 0.005f) && (val >= kSliderStage1Max - 0.005f);
        const bool springAnim = std::abs(rt.gripSpring.x - rt.gripSpring.target) > 0.02 || std::abs(rt.gripSpring.v) > 0.08;
        if (stage2Pulse || springAnim || rt.edit.focused) {
            axisAnim = true;
        }
    }

    return toggleAnim || chevAnim || dropAnim || trigPresetAnim || itemPresetAnim || tipAnim || toastAnim || axisAnim;
}

const CameraControlsView::HitZone* CameraControlsView::HitTest(D2D1_POINT_2F pt) const {
    for (const auto& z : hitZones_) {
        if (D2dUI::ContainsPt(z.rect, pt)) {
            return &z;
        }
    }
    return nullptr;
}

void CameraControlsView::ShowTooltipForZone(const HitZone* zone) {
    if (!zone) {
        tooltip_.Hide();
        return;
    }
    const auto& str = GetCameraStrings(state_.locale, state_.telemetry.inPhotography);
    std::wstring text = zone->tooltip;
    if (zone->id == ControlId::PushGrip && zone->itemIndex >= 0 && zone->itemIndex < 4) {
        if (AxisSupportsStage2(zone->itemIndex)) {
            text = axes_[zone->itemIndex].stage2Armed ? str.pushGripStage2Tooltip : str.pushGripStage1Tooltip;
        } else {
            text = str.pushGripStage1Tooltip;
        }
    }
    if (text.empty()) {
        tooltip_.Hide();
        return;
    }
    tooltip_.Show(text, zone->rect, kCanvasWidth, zone->tooltipBottom);
}

void CameraControlsView::HideTooltip() {
    tooltip_.Hide();
}

void CameraControlsView::UpdateHover(D2D1_POINT_2F pt) {
    const HitZone* zone = HitTest(pt);
    const ControlId nextId = zone ? zone->id : ControlId::None;
    const int nextItem = zone ? zone->itemIndex : -1;
    const bool hoverChanged = (hoverId_ != nextId || hoverItemIndex_ != nextItem);
    hoverId_ = nextId;
    hoverItemIndex_ = nextItem;
    const bool prevTipVis = tooltip_.visible;
    const std::wstring prevTipText = tooltip_.text;
    ShowTooltipForZone(zone);
    if (hoverChanged || prevTipVis != tooltip_.visible || prevTipText != tooltip_.text) {
        RequestRender();
    }
}

void CameraControlsView::TriggerToast(const std::wstring& message) {
    toast_.Trigger(message);
    RequestRender();
}

void CameraControlsView::SetComboOpen(bool open) {
    if (comboOpen_ == open) return;
    comboOpen_ = open;
    chevronSpring_.AnimateTo(open ? 1.0 : 0.0);
    comboDropSpring_.AnimateTo(open ? 1.0 : 0.0);
    if (open) {
        for (size_t i = 0; i < itemPresetMorphs_.size(); ++i) {
            itemPresetMorphs_[i].PlayEntrance(d2d_, kSpeedPresets[i].type);
        }
    }
    RebuildLayout();
    NotifyLayoutChanged();
    RequestRender();
}

void CameraControlsView::OpenContextMenu(D2D1_POINT_2F pt) {
    contextMenu_.Open(pt, kCanvasWidth, kCanvasHeight);
    RebuildLayout();
    NotifyLayoutChanged();
    RequestRender();
}

void CameraControlsView::CloseContextMenu() {
    if (!contextMenu_.Close()) return;
    RebuildLayout();
    NotifyLayoutChanged();
    RequestRender();
}

void CameraControlsView::DispatchCommand() const {
    if (!callbacks_.onCommand) return;
    CameraHost::ControlCommand cmd{};
    cmd.masterSpeed = (state_.telemetry.masterSpeed > 0.0f) ? state_.telemetry.masterSpeed : 1.0f;
    cmd.horizontalScale = state_.horizontalScale;
    cmd.verticalScale = state_.verticalScale;
    cmd.rotationScale = state_.rotationScale;
    cmd.tiltScale = state_.tiltScale;
    cmd.sprintMultiplier = (state_.telemetry.sprintMultiplier > 0.0f) ? state_.telemetry.sprintMultiplier : 3.5f;
    cmd.tiltAngle = state_.telemetry.tiltAngle;
    cmd.noclipEnabled = state_.noclipEnabled;
    callbacks_.onCommand(cmd);
}

void CameraControlsView::ApplyAxisScale(int axis, float value, bool syncEditText) {
    if (axis < 0 || axis >= 4) return;
    const float clamped = RoundAxisScale(axis, value);
    if (std::abs(AxisValue(axis) - clamped) <= 0.0001f) return;
    SetAxisValueRaw(axis, clamped);
    if (syncEditText && !axes_[axis].edit.focused) {
        axes_[axis].edit.text = FormatScaleNumber(clamped);
    }
    trigPresetMorph_.SetPreset(
        d2d_, ResolveGearPreset(state_.horizontalScale, state_.verticalScale, state_.rotationScale, state_.tiltScale));
    DispatchCommand();
    RequestRender();
}

void CameraControlsView::ApplyPresetSpeed(float speed) {
    for (int i = 0; i < 4; ++i) {
        const float val = RoundAxisScale(i, speed);
        SetAxisValueRaw(i, val);
        axes_[i].stage2Armed = AxisSupportsStage2(i) && (val >= kSliderStage1Max - 0.005f);
        if (!axes_[i].edit.focused) {
            axes_[i].edit.text = FormatScaleNumber(val);
        }
    }
    trigPresetMorph_.SetPreset(
        d2d_, ResolveGearPreset(state_.horizontalScale, state_.verticalScale, state_.rotationScale, state_.tiltScale));
    DispatchCommand();
    RequestRender();
}

float CameraControlsView::SliderValueFromX(int axis, D2D1_RECT_F sliderRect, float xDip) {
    const float usable = std::max(1.0f, (sliderRect.right - sliderRect.left) - 26.0f);
    const float rawRatio = (xDip - sliderRect.left - 13.0f) / usable;

    if (rawRatio < 1.0f || !AxisSupportsStage2(axis) || !sliderPressArmed_) {
        const float clampedRatio = std::clamp(rawRatio, 0.0f, 1.0f);
        const float val = kSliderMin + clampedRatio * (kSliderStage1Max - kSliderMin);
        const float snapped = RoundAxisScale(axis, val);
        if (snapped < kSliderStage1Max - 0.005f) {
            axes_[axis].stage2Armed = false;
            sliderPressArmed_ = false;
        }
        return snapped;
    }

    const float pastPx = (rawRatio - 1.0f) * usable;
    if (pastPx <= 4.0f) {
        return kSliderStage1Max;
    }
    const float extra = std::pow((pastPx - 4.0f) / 14.0f, 1.55f);
    return SnapStage2Value(axis, kSliderStage1Max + extra);
}

int CameraControlsView::EditingAxisIndex() const {
    for (int i = 0; i < 4; ++i) {
        if (axes_[i].edit.focused) return i;
    }
    return -1;
}

void CameraControlsView::BeginAxisEdit(int axis) {
    if (axis < 0 || axis >= 4) return;
    const bool wasEditing = (EditingAxisIndex() >= 0);
    BlurAllAxes(true, false);
    axes_[axis].edit.BeginFocus(FormatScaleNumber(AxisValue(axis)));
    if (!wasEditing && callbacks_.onInputFocus) callbacks_.onInputFocus(true);
    RequestRender();
}

void CameraControlsView::CommitAxisEdit(int axis, bool blur, bool notifyFocusLoss) {
    if (axis < 0 || axis >= 4) return;
    auto& rt = axes_[axis];
    if (!rt.edit.text.empty()) {
        wchar_t* endPtr = nullptr;
        const float parsed = std::wcstof(rt.edit.text.c_str(), &endPtr);
        if (endPtr != rt.edit.text.c_str() && std::isfinite(parsed)) {
            const float clamped = RoundAxisScale(axis, parsed);
            rt.stage2Armed = AxisSupportsStage2(axis) && (clamped >= kSliderStage1Max - 0.005f);
            ApplyAxisScale(axis, clamped, false);
        }
    }
    if (blur) {
        rt.edit.Blur(FormatScaleNumber(AxisValue(axis)));
        if (notifyFocusLoss && EditingAxisIndex() < 0 && callbacks_.onInputFocus) {
            callbacks_.onInputFocus(false);
        }
    }
    RequestRender();
}

void CameraControlsView::CancelAxisEdit(int axis, bool notifyFocusLoss) {
    if (axis < 0 || axis >= 4) return;
    axes_[axis].edit.Blur(FormatScaleNumber(AxisValue(axis)));
    if (notifyFocusLoss && EditingAxisIndex() < 0 && callbacks_.onInputFocus) {
        callbacks_.onInputFocus(false);
    }
    RequestRender();
}

void CameraControlsView::BlurAllAxes(bool commit, bool notifyFocusLoss) {
    const bool wasEditing = (EditingAxisIndex() >= 0);
    for (int i = 0; i < 4; ++i) {
        if (!axes_[i].edit.focused) continue;
        if (commit) {
            CommitAxisEdit(i, true, false);
        } else {
            CancelAxisEdit(i, false);
        }
    }
    if (wasEditing && notifyFocusLoss && EditingAxisIndex() < 0 && callbacks_.onInputFocus) {
        callbacks_.onInputFocus(false);
    }
}

bool CameraControlsView::HandleAxisKeyDown(WPARAM vk) {
    const int idx = EditingAxisIndex();
    if (idx < 0) return false;

    if (vk == VK_RETURN) {
        CommitAxisEdit(idx, true);
        return true;
    }
    if (vk == VK_ESCAPE) {
        CancelAxisEdit(idx);
        return true;
    }

    const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    bool textChanged = false;
    if (axes_[idx].edit.HandleNavigationKey(vk, ctrl, textChanged)) {
        RequestRender();
        return true;
    }
    return true;
}

bool CameraControlsView::HandleAxisChar(wchar_t ch) {
    const int idx = EditingAxisIndex();
    if (idx < 0) return false;
    auto& edit = axes_[idx].edit;

    const bool isDigit = (ch >= L'0' && ch <= L'9');
    const bool isDot = (ch == L'.');
    if (!isDigit && !isDot) {
        return ch >= 0x20;
    }

    edit.DeleteSelection();
    if (isDot && edit.text.find(L'.') != std::wstring::npos) {
        return true;
    }
    if (edit.text.size() < 6) {
        edit.text.insert(edit.caret, 1, ch);
        ++edit.caret;
        edit.blinkOrigin = std::chrono::steady_clock::now();
        RequestRender();
    }
    return true;
}

HCURSOR CameraControlsView::QueryCursor(D2D1_POINT_2F ptDip) const {
    if (scrubbingAxis_ >= 0) {
        return cursorSizeWe_;
    }
    const HitZone* zone = HitTest(ptDip);
    if (!zone) return cursorArrow_;
    if (zone->id == ControlId::PushGrip) return cursorSizeWe_;
    if (zone->id == ControlId::PushInput) return cursorIBeam_;
    return cursorArrow_;
}

bool CameraControlsView::HandleInput(HWND, UINT msg, WPARAM wParam, LPARAM lParam, D2D1_POINT_2F ptDip) {
    if (msg == WM_MOUSEMOVE) {
        if (scrubbingAxis_ >= 0 && scrubbingAxis_ < 4) {
            auto& rt = axes_[scrubbingAxis_];
            rt.currentDragX = ptDip.x;
            const float dx = rt.currentDragX - rt.dragStartX;
            if (std::abs(dx) >= 3.0f) {
                rt.didScrub = true;
            }
            rt.gripSpring.AnimateTo(std::tanh(dx / 38.0) * 6.0);
            rt.pushDir = (dx > 4.0f) ? 1 : ((dx < -4.0f) ? -1 : 0);
            RequestRender();
            return true;
        }
        if (draggingSlider_ >= 0 && draggingSlider_ < 4) {
            ApplyAxisScale(draggingSlider_, SliderValueFromX(draggingSlider_, axes_[draggingSlider_].sliderRect, ptDip.x));
            return true;
        }
        if (pendingDrag_) {
            if (std::hypot(ptDip.x - dragDownPt_.x, ptDip.y - dragDownPt_.y) >= 3.0f) {
                pendingDrag_ = false;
                if (callbacks_.onDragStart) callbacks_.onDragStart();
            }
            return true;
        }
        UpdateHover(ptDip);
        return true;
    }

    if (msg == WM_MOUSELEAVE) {
        hoverId_ = ControlId::None;
        hoverItemIndex_ = -1;
        HideTooltip();
        RequestRender();
        return true;
    }

    if (msg == WM_CAPTURECHANGED) {
        pendingDrag_ = false;
        if (draggingSlider_ >= 0 && draggingSlider_ < 4) {
            axes_[draggingSlider_].stage2Armed =
                AxisSupportsStage2(draggingSlider_) && (AxisValue(draggingSlider_) >= kSliderStage1Max - 0.005f);
            draggingSlider_ = -1;
        }
        if (scrubbingAxis_ >= 0 && scrubbingAxis_ < 4) {
            auto& rt = axes_[scrubbingAxis_];
            rt.scrubbing = false;
            rt.didScrub = false;
            rt.pushDir = 0;
            rt.gripSpring.AnimateTo(0.0);
            rt.stage2Armed =
                AxisSupportsStage2(scrubbingAxis_) && (AxisValue(scrubbingAxis_) >= kSliderStage1Max - 0.005f);
            scrubbingAxis_ = -1;
        }
        sliderPressArmed_ = false;
        scrubPressArmed_ = false;
        pressedId_ = ControlId::None;
        pressedItemIndex_ = -1;
        RequestRender();
        return true;
    }

    if (msg == WM_RBUTTONDOWN) {
        if (D2dUI::ContainsPt(cardRect_, ptDip)) {
            BlurAllAxes(true);
            OpenContextMenu(ptDip);
            return true;
        }
        return false;
    }

    if (msg == WM_LBUTTONDOWN) {
        const HitZone* zone = HitTest(ptDip);
        if (contextMenu_.visible && (!zone || zone->id != ControlId::ContextCloseItem)) {
            CloseContextMenu();
        }
        if (comboOpen_ && (!zone || (zone->id != ControlId::ComboTrigger && zone->id != ControlId::ComboItem))) {
            SetComboOpen(false);
        }
        if (!zone) {
            BlurAllAxes(true);
            return false;
        }
        if (zone->id != ControlId::PushInput) {
            BlurAllAxes(true);
        }

        if (zone->id == ControlId::SliderTrack && zone->itemIndex >= 0 && zone->itemIndex < 4) {
            draggingSlider_ = zone->itemIndex;
            focusedSlider_ = zone->itemIndex;
            sliderPressArmed_ = AxisSupportsStage2(draggingSlider_) &&
                axes_[draggingSlider_].stage2Armed &&
                (AxisValue(draggingSlider_) >= kSliderStage1Max - 0.005f);
            ApplyAxisScale(draggingSlider_, SliderValueFromX(draggingSlider_, axes_[draggingSlider_].sliderRect, ptDip.x));
            return true;
        }

        if (zone->id == ControlId::PushGrip && zone->itemIndex >= 0 && zone->itemIndex < 4) {
            scrubbingAxis_ = zone->itemIndex;
            focusedSlider_ = zone->itemIndex;
            auto& rt = axes_[scrubbingAxis_];
            rt.scrubbing = true;
            rt.didScrub = false;
            rt.pushDir = 0;
            rt.dragStartX = ptDip.x;
            rt.currentDragX = ptDip.x;
            rt.accumValue = AxisValue(scrubbingAxis_);
            scrubPressArmed_ = AxisSupportsStage2(scrubbingAxis_) &&
                rt.stage2Armed &&
                (AxisValue(scrubbingAxis_) >= kSliderStage1Max - 0.005f);
            HideTooltip();
            RequestRender();
            return true;
        }

        if (zone->id == ControlId::PushInput && zone->itemIndex >= 0 && zone->itemIndex < 4) {
            focusedSlider_ = zone->itemIndex;
            BeginAxisEdit(zone->itemIndex);
            return true;
        }

        if (zone->id == ControlId::CardDrag) {
            pendingDrag_ = true;
            dragDownPt_ = ptDip;
            return true;
        }

        pressedId_ = zone->id;
        pressedItemIndex_ = zone->itemIndex;
        RequestRender();
        return true;
    }

    if (msg == WM_LBUTTONUP) {
        pendingDrag_ = false;
        if (draggingSlider_ >= 0 && draggingSlider_ < 4) {
            axes_[draggingSlider_].stage2Armed =
                AxisSupportsStage2(draggingSlider_) && (AxisValue(draggingSlider_) >= kSliderStage1Max - 0.005f);
            draggingSlider_ = -1;
            sliderPressArmed_ = false;
            RequestRender();
            return true;
        }
        if (scrubbingAxis_ >= 0 && scrubbingAxis_ < 4) {
            const int idx = scrubbingAxis_;
            auto& rt = axes_[idx];
            rt.scrubbing = false;
            rt.didScrub = false;
            rt.pushDir = 0;
            rt.gripSpring.AnimateTo(0.0);
            rt.stage2Armed = AxisSupportsStage2(idx) && (AxisValue(idx) >= kSliderStage1Max - 0.005f);
            scrubbingAxis_ = -1;
            scrubPressArmed_ = false;
            RequestRender();
            return true;
        }
        const ControlId clicked = pressedId_;
        const int clickedItem = pressedItemIndex_;
        pressedId_ = ControlId::None;
        pressedItemIndex_ = -1;

        const HitZone* zone = HitTest(ptDip);
        if (zone && zone->id == clicked && zone->itemIndex == clickedItem) {
            const auto& str = GetCameraStrings(state_.locale, state_.telemetry.inPhotography);
            switch (clicked) {
            case ControlId::TelemetryBtn:
                if (callbacks_.onOpenHud) callbacks_.onOpenHud();
                break;
            case ControlId::CloseBtn:
            case ControlId::ContextCloseItem:
                CloseContextMenu();
                HideTooltip();
                BlurAllAxes(true);
                if (callbacks_.onClose) callbacks_.onClose();
                break;
            case ControlId::NoclipToggle:
                state_.noclipEnabled = !state_.noclipEnabled;
                toggleSpring_.AnimateTo(state_.noclipEnabled ? 1.0 : 0.0);
                DispatchCommand();
                break;
            case ControlId::ComboTrigger:
                SetComboOpen(!comboOpen_);
                break;
            case ControlId::ComboItem:
                if (clickedItem >= 0 && clickedItem < static_cast<int>(kSpeedPresets.size())) {
                    if (kSpeedPresets[clickedItem].hasSpeed) {
                        ApplyPresetSpeed(kSpeedPresets[clickedItem].speed);
                    }
                    SetComboOpen(false);
                }
                break;
            case ControlId::ResetAxisBtn:
                if (clickedItem >= 0 && clickedItem < 4) {
                    axes_[clickedItem].stage2Armed = false;
                    ApplyAxisScale(clickedItem, 1.0f);
                }
                break;
            case ControlId::SaveBtn:
                BlurAllAxes(true);
                if (callbacks_.onSave) callbacks_.onSave();
                TriggerToast(str.saveStatusSuccess);
                break;
            case ControlId::ResetAllBtn:
                BlurAllAxes(false);
                state_.noclipEnabled = false;
                state_.horizontalScale = 1.0f;
                state_.verticalScale = 1.0f;
                state_.rotationScale = 1.0f;
                state_.tiltScale = 1.0f;
                for (auto& ax : axes_) {
                    ax.stage2Armed = false;
                    ax.edit.text = FormatScaleNumber(1.0f);
                }
                toggleSpring_.AnimateTo(0.0);
                trigPresetMorph_.SetPreset(
                    d2d_, ResolveGearPreset(state_.horizontalScale, state_.verticalScale, state_.rotationScale, state_.tiltScale));
                if (callbacks_.onResetAll) callbacks_.onResetAll();
                TriggerToast(str.resetStatusSuccess);
                break;
            default:
                break;
            }
        }
        RequestRender();
        return true;
    }

    if (msg == WM_MOUSEWHEEL) {
        const HitZone* zone = HitTest(ptDip);
        if (zone &&
            (zone->id == ControlId::SliderTrack || zone->id == ControlId::PushGrip || zone->id == ControlId::PushInput) &&
            zone->itemIndex >= 0 && zone->itemIndex < 4) {
            const int idx = zone->itemIndex;
            const short deltaZ = GET_WHEEL_DELTA_WPARAM(wParam);
            const float dir = (deltaZ > 0) ? 1.0f : -1.0f;
            const float cur = AxisValue(idx);
            const float baseStep = (cur >= 15.0f) ? 1.0f : ((cur >= kSliderStage1Max) ? 0.5f : kSliderStep);
            const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            const float step = shift ? (baseStep * 5.0f) : baseStep;
            float next = RoundAxisScale(idx, cur + dir * step);
            if (dir > 0.0f && cur < kSliderStage1Max - 0.005f && next >= kSliderStage1Max - 0.005f) {
                next = kSliderStage1Max;
            }
            axes_[idx].stage2Armed = AxisSupportsStage2(idx) && (next >= kSliderStage1Max - 0.005f);
            ApplyAxisScale(idx, next);
            return true;
        }
        return false;
    }

    if (msg == WM_KEYDOWN) {
        if (EditingAxisIndex() >= 0) {
            return HandleAxisKeyDown(wParam);
        }
        if (wParam == VK_ESCAPE) {
            if (contextMenu_.visible) {
                CloseContextMenu();
                return true;
            }
            if (comboOpen_) {
                SetComboOpen(false);
                return true;
            }
            HideTooltip();
            if (callbacks_.onClose) callbacks_.onClose();
            return true;
        }
        if (wParam == 'N' && state_.telemetry.inPhotography) {
            state_.noclipEnabled = !state_.noclipEnabled;
            toggleSpring_.AnimateTo(state_.noclipEnabled ? 1.0 : 0.0);
            DispatchCommand();
            RequestRender();
            return true;
        }
        if (focusedSlider_ >= 0 && focusedSlider_ < 4) {
            float dir = 0.0f;
            if (wParam == VK_LEFT || wParam == VK_DOWN) dir = -1.0f;
            else if (wParam == VK_RIGHT || wParam == VK_UP) dir = 1.0f;
            if (dir != 0.0f) {
                const float cur = AxisValue(focusedSlider_);
                const float baseStep = (cur >= 15.0f) ? 1.0f : ((cur >= kSliderStage1Max) ? 0.5f : kSliderStep);
                const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
                const float step = shift ? (baseStep * 5.0f) : baseStep;
                float next = RoundAxisScale(focusedSlider_, cur + dir * step);
                if (dir > 0.0f && cur < kSliderStage1Max - 0.005f && next >= kSliderStage1Max - 0.005f) {
                    next = kSliderStage1Max;
                }
                axes_[focusedSlider_].stage2Armed =
                    AxisSupportsStage2(focusedSlider_) && (next >= kSliderStage1Max - 0.005f);
                ApplyAxisScale(focusedSlider_, next);
                return true;
            }
        }
    }

    if (msg == WM_CHAR) {
        if (EditingAxisIndex() >= 0) {
            return HandleAxisChar(static_cast<wchar_t>(wParam));
        }
        return false;
    }

    (void)lParam;
    return false;
}

void CameraControlsView::CollectHitRects(std::vector<D2D1_RECT_F>& outHitRects) const {
    outHitRects.clear();
    outHitRects.push_back(cardRect_);
    if (comboOpen_) {
        outHitRects.push_back(comboDropdownRect_);
    }
    if (contextMenu_.visible) {
        outHitRects.push_back(contextMenu_.rect);
    }
}

void CameraControlsView::OnWindowDeactivated() {
    hoverId_ = ControlId::None;
    hoverItemIndex_ = -1;
    pressedId_ = ControlId::None;
    pressedItemIndex_ = -1;
    draggingSlider_ = -1;
    scrubbingAxis_ = -1;
    sliderPressArmed_ = false;
    scrubPressArmed_ = false;
    pendingDrag_ = false;
    for (auto& ax : axes_) {
        ax.scrubbing = false;
        ax.didScrub = false;
        ax.pushDir = 0;
        ax.gripSpring.AnimateTo(0.0);
    }
    BlurAllAxes(true);
    CloseContextMenu();
    if (comboOpen_) {
        SetComboOpen(false);
    }
    HideTooltip();
    RequestRender();
}

void CameraControlsView::RequestRender() const {
    if (requestRender_) requestRender_();
}

void CameraControlsView::NotifyLayoutChanged() const {
    if (onLayoutChanged_) onLayoutChanged_();
}

} // namespace CameraUI
