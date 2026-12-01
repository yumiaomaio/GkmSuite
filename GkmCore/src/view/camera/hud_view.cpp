/**
 * @file hud_view.cpp
 * @brief Direct2D renderer and interaction controller for the bottom telemetry ribbon HUD.
 *
 * Key Mechanisms:
 * - Telemetry Ribbon Layout: 1.0x/1.25x scaling, fixed-width tabular coordinate/angle
 *   slots, morphing speed gear & noclip indicators, and theme actions.
 * - Dirty-Checked Updates: Skips redundant repaints when formatted telemetry strings and state
 *   flags are unchanged across 60Hz telemetry pushes.
 * - Resource Caching: Reuses a single mutable ID2D1SolidColorBrush and pre-created DWrite text
 *   formats and SVG geometries across frames.
 */

#include "view/camera/hud_view.hpp"
#include "view/common/svg_path.hpp"

#include <algorithm>
#include <cmath>

namespace CameraUI {
namespace {

constexpr char kCubeSolidD[] =
    "m21 7.5-9-5.25L3 7.5m18 0-9 5.25m9-5.25v9l-9 5.25M3 7.5l9 5.25M3 7.5v9l9 5.25m0-9v9";
constexpr char kCubeGhostD[] =
    "m21 7.5-2.25-1.313M21 7.5v2.25m0-2.25-2.25 1.313M3 7.5l2.25-1.313M3 7.5l2.25 1.313M3 7.5v2.25m9 3 2.25-1.313M12 12.75l-2.25-1.313M12 12.75V15m0 6.75 2.25-1.313M12 21.75V19.5m0 2.25-2.25-1.313m0-16.875L12 2.25l2.25 1.313M21 14.25v2.25l-2.25 1.313m-13.5 0L3 16.5v-2.25";
constexpr char kTuneIconD[] =
    "M 4,21 V 14 M 4,10 V 3 M 12,21 V 12 M 12,8 V 3 M 20,21 V 16 M 20,12 V 3 M 1,14 H 7 M 9,8 H 15 M 17,16 H 23";
constexpr char kCloseIconD[] =
    "M6 6L18 18M18 6L6 18";

} // namespace

CameraHudView::CameraHudView(ID2D1Factory1* d2d, IDWriteFactory* dwrite)
    : d2d_(d2d), dwrite_(dwrite)
{
    formatted_ = BuildFormatted();
    noclipSpring_.stiffness = 400.0;
    noclipSpring_.damping = 28.0;
    noclipSpring_.SnapTo(state_.noclipEnabled ? 1.0 : 0.0);
    EnsureResources();
    lastTickTime_ = std::chrono::steady_clock::now();
    RebuildLayout();
}

void CameraHudView::TriggerEntrance() {
    EnsureResources();
    gearMorph_.PlayEntrance(d2d_, formatted_.gearPreset);
    RequestRender();
}

void CameraHudView::EnsureResources() {
    if (!d2d_ || !dwrite_) return;
    if (!fmtTooltip_) {
        const wchar_t* uiFont = L"Segoe UI";
        const wchar_t* monoFont = L"Consolas";
        const wchar_t* tipFont = L"Microsoft YaHei UI";

        fmtCam_[0] = MakeCameraFont(dwrite_, uiFont, 11.0f, DWRITE_FONT_WEIGHT_BOLD);
        fmtCam_[1] = MakeCameraFont(dwrite_, uiFont, 13.0f, DWRITE_FONT_WEIGHT_BOLD);
        fmtBadge_[0] = MakeCameraFont(dwrite_, uiFont, 9.0f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtBadge_[1] = MakeCameraFont(dwrite_, uiFont, 10.5f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtAxis_[0] = MakeCameraFont(dwrite_, uiFont, 11.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        fmtAxis_[1] = MakeCameraFont(dwrite_, uiFont, 12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        fmtMono_[0] = MakeCameraFont(dwrite_, monoFont, 12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtMono_[1] = MakeCameraFont(dwrite_, monoFont, 15.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtGear_[0] = MakeCameraFont(dwrite_, monoFont, 11.5f, DWRITE_FONT_WEIGHT_BOLD);
        fmtGear_[1] = MakeCameraFont(dwrite_, monoFont, 13.5f, DWRITE_FONT_WEIGHT_BOLD);
        fmtNoclip_[0] = MakeCameraFont(dwrite_, monoFont, 10.5f, DWRITE_FONT_WEIGHT_BOLD);
        fmtNoclip_[1] = MakeCameraFont(dwrite_, monoFont, 12.0f, DWRITE_FONT_WEIGHT_BOLD);
        fmtTooltip_ = MakeCameraFont(dwrite_, tipFont, 11.0f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    if (!geoTune_) {
        noclipMorph_.InitPair(d2d_, kCubeSolidD, kCubeGhostD, 400.0, 28.0, false);
        noclipMorph_.SnapTarget(state_.noclipEnabled);
        gearMorph_.PlayEntrance(d2d_, formatted_.gearPreset);
        geoTune_ = D2dUI::CreateGeometryFromSvgPath(d2d_, kTuneIconD);
        geoClose_ = D2dUI::CreateGeometryFromSvgPath(d2d_, kCloseIconD);
        roundStroke_ = D2dUI::MakeRoundStrokeStyle(d2d_);
    }
}

CameraHudView::FormattedCache CameraHudView::BuildFormatted() const {
    FormattedCache fc{};
    fc.posX = FormatPosition(state_.telemetry.posX);
    fc.posZ = FormatPosition(state_.telemetry.posZ);
    fc.posY = FormatPosition(state_.telemetry.posY);
    fc.pitch = FormatRotation(state_.telemetry.pitch);
    fc.yaw = FormatRotation(state_.telemetry.yaw);
    fc.roll = FormatRotation(state_.telemetry.roll);
    fc.focal = FormatFocal(state_.telemetry.focalLength, state_.telemetry.fov);
    const float roundedH = std::round(state_.horizontalScale * 100.0f) / 100.0f;
    fc.gearText = FormatMultiplier2(roundedH);
    fc.gearPreset = ResolveGearPreset(
        state_.horizontalScale, state_.verticalScale,
        state_.rotationScale, state_.tiltScale);
    return fc;
}

void CameraHudView::SetState(const CameraState& next) {
    const bool noclipChanged = (state_.noclipEnabled != next.noclipEnabled);
    const bool modeChanged = (state_.telemetry.inPhotography != next.telemetry.inPhotography);
    const bool themeChanged = (state_.theme != next.theme);
    const bool localeChanged = (state_.locale != next.locale);

    state_ = next;
    const FormattedCache nextFmt = BuildFormatted();

    const bool fmtChanged =
        formatted_.posX != nextFmt.posX ||
        formatted_.posZ != nextFmt.posZ ||
        formatted_.posY != nextFmt.posY ||
        formatted_.pitch != nextFmt.pitch ||
        formatted_.yaw != nextFmt.yaw ||
        formatted_.roll != nextFmt.roll ||
        formatted_.focal != nextFmt.focal ||
        formatted_.gearText != nextFmt.gearText ||
        formatted_.gearPreset != nextFmt.gearPreset;

    const bool widthAffectingChanged =
        localeChanged ||
        modeChanged ||
        formatted_.posX.size() != nextFmt.posX.size() ||
        formatted_.posZ.size() != nextFmt.posZ.size() ||
        formatted_.posY.size() != nextFmt.posY.size() ||
        formatted_.pitch.size() != nextFmt.pitch.size() ||
        formatted_.yaw.size() != nextFmt.yaw.size() ||
        formatted_.roll.size() != nextFmt.roll.size() ||
        formatted_.focal.size() != nextFmt.focal.size() ||
        formatted_.gearText.size() != nextFmt.gearText.size();

    const bool presetChanged = (formatted_.gearPreset != nextFmt.gearPreset);
    formatted_ = nextFmt;

    if (noclipChanged) {
        noclipSpring_.AnimateTo(state_.noclipEnabled ? 1.0 : 0.0);
        noclipMorph_.SetTarget(state_.noclipEnabled);
    }
    if (presetChanged) {
        gearMorph_.SetPreset(d2d_, formatted_.gearPreset);
    }

    if (widthAffectingChanged) {
        layoutDirty_ = true;
        RebuildLayout();
        NotifyLayoutChanged();
    }

    if (noclipChanged || modeChanged || themeChanged || localeChanged || fmtChanged) {
        RequestRender();
    }
}

void CameraHudView::RebuildLayout() {
    EnsureResources();
    layoutDirty_ = false;
    hitZones_.clear();
    dividerXs_.clear();

    const int sIdx = isLargeScale_ ? 1 : 0;
    const auto& str = GetCameraStrings(state_.locale, state_.telemetry.inPhotography);

    const float padLeft = isLargeScale_ ? 15.0f : 12.0f;
    const float padRight = isLargeScale_ ? 13.0f : 10.0f;
    const float pillH = isLargeScale_ ? 44.0f : 36.0f;
    constexpr float pillBottom = kCanvasHeight - 6.0f;
    const float pillTop = pillBottom - pillH;
    const float cy = (pillTop + pillBottom) * 0.5f;

    auto measure = [&](IDWriteTextFormat* fmt, const std::wstring& txt, float minW = 0.0f) {
        return std::max(minW, MeasureWidth(dwrite_, fmt, txt));
    };

    const float posSlotMin = measure(fmtMono_[sIdx].Get(), L"+00.000");
    const float rotSlotMin = measure(fmtMono_[sIdx].Get(), L"+180.0°");
    const float focalMin = measure(fmtMono_[sIdx].Get(), L"100mm");

    const float posXW = measure(fmtMono_[sIdx].Get(), formatted_.posX, posSlotMin) + 2.0f;
    const float posZW = measure(fmtMono_[sIdx].Get(), formatted_.posZ, posSlotMin) + 2.0f;
    const float posYW = measure(fmtMono_[sIdx].Get(), formatted_.posY, posSlotMin) + 2.0f;
    const float pitchW = measure(fmtMono_[sIdx].Get(), formatted_.pitch, rotSlotMin) + 2.0f;
    const float yawW = measure(fmtMono_[sIdx].Get(), formatted_.yaw, rotSlotMin) + 2.0f;
    const float rollW = measure(fmtMono_[sIdx].Get(), formatted_.roll, rotSlotMin) + 2.0f;
    const float focalW = measure(fmtMono_[sIdx].Get(), formatted_.focal, focalMin) + 2.0f;

    const float camLabelW = measure(fmtCam_[sIdx].Get(), L"CAM");
    const float camBarW = isLargeScale_ ? 3.5f : 3.0f;
    const float camBarGap = isLargeScale_ ? 8.0f : 7.0f;
    const float camBtnW = 3.0f + camBarW + camBarGap + camLabelW + (isLargeScale_ ? 5.0f : 4.0f) + 3.0f;

    const float badgePadX = isLargeScale_ ? 5.5f : 4.5f;
    const float badgeH = isLargeScale_ ? 16.0f : 14.0f;
    const float posBadgeW = measure(fmtBadge_[sIdx].Get(), L"POS") + badgePadX * 2.0f;
    const float rotBadgeW = measure(fmtBadge_[sIdx].Get(), L"ROT") + badgePadX * 2.0f;
    const float lensBadgeW = measure(fmtBadge_[sIdx].Get(), str.hudFocal) + badgePadX * 2.0f;

    const float axisGap = isLargeScale_ ? 2.0f : 1.5f;
    const float valGap = isLargeScale_ ? 10.0f : 8.0f;
    const float capGap = isLargeScale_ ? 8.5f : 7.5f;
    const float lensCapGap = isLargeScale_ ? 7.5f : 6.5f;
    const float groupGap = isLargeScale_ ? 11.0f : 9.0f;

    const float lblXW = measure(fmtAxis_[sIdx].Get(), L"X");
    const float lblZW = measure(fmtAxis_[sIdx].Get(), L"Z");
    const float lblYW = measure(fmtAxis_[sIdx].Get(), L"Y");
    const float lblPW = measure(fmtAxis_[sIdx].Get(), L"P");
    const float lblRW = measure(fmtAxis_[sIdx].Get(), L"R");

    const float posGroupW = posBadgeW + capGap + lblXW + axisGap + posXW + valGap + lblZW + axisGap + posZW + valGap + lblYW + axisGap + posYW;
    const float rotGroupW = rotBadgeW + capGap + lblPW + axisGap + pitchW + valGap + lblYW + axisGap + yawW + valGap + lblRW + axisGap + rollW;
    const float lensGroupW = lensBadgeW + lensCapGap + focalW;

    const float bracketW = isLargeScale_ ? 5.0f : 4.5f;
    const float gearIconW = isLargeScale_ ? 22.0f : 18.0f;
    const float gearValW = std::max(
        measure(fmtGear_[sIdx].Get(), L"3.00x", 32.0f),
        measure(fmtGear_[sIdx].Get(), formatted_.gearText, 32.0f));
    const float gearBtnW = 3.0f + bracketW + 4.0f + gearIconW + 3.5f + gearValW + 4.0f + bracketW + 3.0f;

    const bool showNoclip = state_.telemetry.inPhotography;
    const float noclipIconSz = isLargeScale_ ? 18.0f : 15.5f;
    const float noclipTextW = measure(fmtNoclip_[sIdx].Get(), L"SOLID", 32.0f);
    const float noclipBtnW = 5.0f + noclipIconSz + (isLargeScale_ ? 6.0f : 5.0f) + noclipTextW + 5.0f;

    const float divLastGap = isLargeScale_ ? 9.0f : 7.0f;
    const float roundBtnSz = isLargeScale_ ? 28.0f : 24.0f;
    const float tuneGap = isLargeScale_ ? 6.0f : 5.0f;
    const float actionsW = roundBtnSz + tuneGap + roundBtnSz;
    const float noclipSegmentW = showNoclip ? (groupGap + noclipBtnW + groupGap + 1.0f) : 0.0f;

    const float totalW =
        padLeft +
        camBtnW + 3.0f +
        posGroupW + groupGap + 1.0f + groupGap +
        rotGroupW + groupGap + 1.0f + groupGap +
        lensGroupW + groupGap + 1.0f + groupGap +
        gearBtnW + groupGap + 1.0f +
        noclipSegmentW +
        divLastGap +
        actionsW +
        padRight;

    const float pillLeft = (kCanvasWidth - totalW) * 0.5f;
    pillRect_ = D2D1::RectF(pillLeft, pillTop, pillLeft + totalW, pillBottom);

    float x = pillLeft + padLeft;
    const float btnHalfH = isLargeScale_ ? 14.0f : 11.0f;

    const D2D1_RECT_F camBtnR = D2D1::RectF(x, cy - btnHalfH, x + camBtnW, cy + btnHalfH);
    const float camBarH = isLargeScale_ ? 17.5f : 15.0f;
    camBarRect_ = D2D1::RectF(x + 3.0f, cy - camBarH * 0.5f, x + 3.0f + camBarW, cy + camBarH * 0.5f);
    camLabelRect_ = D2D1::RectF(camBarRect_.right + camBarGap, cy - 10.0f, camBtnR.right - 3.0f, cy + 10.0f);
    hitZones_.push_back({ControlId::ScaleBtn, camBtnR, str.hudToggleScaleTooltip});
    x = camBtnR.right + 3.0f;

    posBadgeRect_ = D2D1::RectF(x, cy - badgeH * 0.5f, x + posBadgeW, cy + badgeH * 0.5f);
    hitZones_.push_back({ControlId::PosGroupBtn, D2D1::RectF(x, cy - btnHalfH, x + posBadgeW, cy + btnHalfH), str.resetGroupPosTooltip});
    x += posBadgeW + capGap;

    lblXRect_ = D2D1::RectF(x, cy - 10.0f, x + lblXW, cy + 10.0f);
    x += lblXW + axisGap;
    hitZones_.push_back({ControlId::PosXBtn, D2D1::RectF(x, cy - btnHalfH, x + posXW, cy + btnHalfH), str.resetPosXTooltip});
    x += posXW + valGap;

    lblZRect_ = D2D1::RectF(x, cy - 10.0f, x + lblZW, cy + 10.0f);
    x += lblZW + axisGap;
    hitZones_.push_back({ControlId::PosZBtn, D2D1::RectF(x, cy - btnHalfH, x + posZW, cy + btnHalfH), str.resetPosZTooltip});
    x += posZW + valGap;

    lblY1Rect_ = D2D1::RectF(x, cy - 10.0f, x + lblYW, cy + 10.0f);
    x += lblYW + axisGap;
    hitZones_.push_back({ControlId::PosYBtn, D2D1::RectF(x, cy - btnHalfH, x + posYW, cy + btnHalfH), str.resetHeightTooltip});
    x += posYW + groupGap;

    dividerXs_.push_back(x);
    x += 1.0f + groupGap;

    rotBadgeRect_ = D2D1::RectF(x, cy - badgeH * 0.5f, x + rotBadgeW, cy + badgeH * 0.5f);
    hitZones_.push_back({ControlId::RotGroupBtn, D2D1::RectF(x, cy - btnHalfH, x + rotBadgeW, cy + btnHalfH), str.resetGroupRotTooltip});
    x += rotBadgeW + capGap;

    lblPRect_ = D2D1::RectF(x, cy - 10.0f, x + lblPW, cy + 10.0f);
    x += lblPW + axisGap;
    hitZones_.push_back({ControlId::PitchBtn, D2D1::RectF(x, cy - btnHalfH, x + pitchW, cy + btnHalfH), str.resetPitchTooltip});
    x += pitchW + valGap;

    lblY2Rect_ = D2D1::RectF(x, cy - 10.0f, x + lblYW, cy + 10.0f);
    x += lblYW + axisGap;
    hitZones_.push_back({ControlId::YawBtn, D2D1::RectF(x, cy - btnHalfH, x + yawW, cy + btnHalfH), str.resetYawTooltip});
    x += yawW + valGap;

    lblRRect_ = D2D1::RectF(x, cy - 10.0f, x + lblRW, cy + 10.0f);
    x += lblRW + axisGap;
    hitZones_.push_back({ControlId::RollBtn, D2D1::RectF(x, cy - btnHalfH, x + rollW, cy + btnHalfH), str.resetRollTooltip});
    x += rollW + groupGap;

    dividerXs_.push_back(x);
    x += 1.0f + groupGap;

    lensBadgeRect_ = D2D1::RectF(x, cy - badgeH * 0.5f, x + lensBadgeW, cy + badgeH * 0.5f);
    hitZones_.push_back({ControlId::LensGroupBtn, D2D1::RectF(x, cy - btnHalfH, x + lensBadgeW, cy + btnHalfH), str.resetGroupLensTooltip});
    x += lensBadgeW + lensCapGap;
    hitZones_.push_back({ControlId::FocalBtn, D2D1::RectF(x, cy - btnHalfH, x + focalW, cy + btnHalfH), str.ribbonResetFocalTooltip});
    x += focalW + groupGap;

    dividerXs_.push_back(x);
    x += 1.0f + groupGap;

    const float gearH = isLargeScale_ ? 26.0f : 22.0f;
    const D2D1_RECT_F gearR = D2D1::RectF(x, cy - gearH * 0.5f, x + gearBtnW, cy + gearH * 0.5f);
    const float brkH = isLargeScale_ ? 18.0f : 15.0f;
    const float gearIconH = isLargeScale_ ? 19.0f : 16.0f;
    bracketLRect_ = D2D1::RectF(x + 3.0f, cy - brkH * 0.5f, x + 3.0f + bracketW, cy + brkH * 0.5f);
    gearIconRect_ = D2D1::RectF(bracketLRect_.right + 4.0f, cy - gearIconH * 0.5f - 0.5f, bracketLRect_.right + 4.0f + gearIconW, cy + gearIconH * 0.5f - 0.5f);
    gearValRect_ = D2D1::RectF(gearIconRect_.right + 3.5f, cy - 10.0f, gearIconRect_.right + 3.5f + gearValW, cy + 10.0f);
    bracketRRect_ = D2D1::RectF(gearValRect_.right + 4.0f, cy - brkH * 0.5f, gearValRect_.right + 4.0f + bracketW, cy + brkH * 0.5f);
    hitZones_.push_back({ControlId::GearBtn, gearR, str.cycleGearTooltip});
    x = gearR.right + groupGap;

    dividerXs_.push_back(x);
    if (showNoclip) {
        x += 1.0f + groupGap;

        const D2D1_RECT_F noclipR = D2D1::RectF(x, cy - gearH * 0.5f, x + noclipBtnW, cy + gearH * 0.5f);
        noclipIconRect_ = D2D1::RectF(x + 5.0f, cy - noclipIconSz * 0.5f, x + 5.0f + noclipIconSz, cy + noclipIconSz * 0.5f);
        noclipBadgeRect_ = D2D1::RectF(noclipIconRect_.right + (isLargeScale_ ? 6.0f : 5.0f), cy - 10.0f, noclipR.right - 5.0f, cy + 10.0f);
        hitZones_.push_back({ControlId::NoclipBtn, noclipR, L""});
        x = noclipR.right + groupGap;

        dividerXs_.push_back(x);
    } else {
        noclipIconRect_ = {};
        noclipBadgeRect_ = {};
    }
    x += 1.0f + divLastGap;

    const D2D1_RECT_F tuneR = D2D1::RectF(x, cy - roundBtnSz * 0.5f, x + roundBtnSz, cy + roundBtnSz * 0.5f);
    hitZones_.push_back({ControlId::TuneBtn, tuneR, str.hudOpenControlsTooltip});
    x = tuneR.right + tuneGap;

    const D2D1_RECT_F closeR = D2D1::RectF(x, cy - roundBtnSz * 0.5f, x + roundBtnSz, cy + roundBtnSz * 0.5f);
    hitZones_.push_back({ControlId::CloseBtn, closeR, str.hudCloseTooltip});

    hitZones_.push_back({ControlId::PillDrag, pillRect_, L""});
}

bool CameraHudView::Render(ID2D1DeviceContext* dc, D2D1_SIZE_F) {
    EnsureResources();
    if (layoutDirty_) {
        RebuildLayout();
    }

    const auto now = std::chrono::steady_clock::now();
    if (!tickInitialized_) {
        tickInitialized_ = true;
        lastTickTime_ = now;
    }
    const double dt = std::clamp(std::chrono::duration<double>(now - lastTickTime_).count(), 0.001, 0.05);
    lastTickTime_ = now;

    noclipSpring_.Step(dt);
    const bool noclipMorphAnim = noclipMorph_.Step(dt);
    const bool gearAnim = gearMorph_.Step(dt);
    if (tooltip_.visible && tooltip_.opacity < 1.0f) {
        tooltip_.opacity = EaseOutCubic(D2dUI::ElapsedMs(tooltip_.animStart, now) / 120.0f);
    }

    const auto pal = GetCameraPalette(state_.theme);
    const auto& str = GetCameraStrings(state_.locale, state_.telemetry.inPhotography);
    const int sIdx = isLargeScale_ ? 1 : 0;
    auto* br = brushCache_.Get(dc, D2dUI::HexColor(0xFFFFFF));
    if (!br) return false;

    const float radius = isLargeScale_ ? 11.0f : 9.0f;
    br->SetColor(D2dUI::RgbaColor(20, 23, 28, 0.847f));
    dc->FillRoundedRectangle(D2D1::RoundedRect(pillRect_, radius, radius), br);
    br->SetColor(D2dUI::RgbaColor(255, 255, 255, 0.18f));
    dc->DrawRoundedRectangle(D2D1::RoundedRect(pillRect_, radius, radius), br, 1.0f);

    const float cy = (pillRect_.top + pillRect_.bottom) * 0.5f;
    const float divHalfH = isLargeScale_ ? 10.0f : 8.0f;
    br->SetColor(D2dUI::RgbaColor(255, 255, 255, 0.141f));
    for (float dx : dividerXs_) {
        dc->FillRectangle(D2D1::RectF(dx, cy - divHalfH, dx + 1.0f, cy + divHalfH), br);
    }

    auto drawBtnHover = [&](ControlId id, float r, D2D1_COLOR_F hoverBg, D2D1_COLOR_F hoverBd, D2D1_COLOR_F pressBg, D2D1_COLOR_F pressBd) {
        const bool prs = (pressedId_ == id);
        const bool hov = (hoverId_ == id);
        if (!prs && !hov) return;
        for (const auto& z : hitZones_) {
            if (z.id != id) continue;
            br->SetColor(prs ? pressBg : hoverBg);
            dc->FillRoundedRectangle(D2D1::RoundedRect(z.rect, r, r), br);
            if ((prs ? pressBd.a : hoverBd.a) > 0.0f) {
                br->SetColor(prs ? pressBd : hoverBd);
                dc->DrawRoundedRectangle(D2D1::RoundedRect(z.rect, r, r), br, 1.0f);
            }
            break;
        }
    };

    const D2D1_COLOR_F whiteHover = D2dUI::RgbaColor(255, 255, 255, 0.133f);
    const D2D1_COLOR_F subtleHover = D2dUI::RgbaColor(255, 255, 255, 0.102f);
    const D2D1_COLOR_F zeroCol = D2D1::ColorF(0, 0, 0, 0);

    drawBtnHover(ControlId::ScaleBtn, 4.0f, subtleHover, pal.accentHoverBorder, pal.accentPressedBg, pal.accent);
    drawBtnHover(ControlId::PosGroupBtn, 4.5f, whiteHover, D2dUI::RgbaColor(255, 255, 255, 0.267f), D2dUI::RgbaColor(255, 255, 255, 0.267f), D2dUI::RgbaColor(255, 255, 255, 0.533f));
    drawBtnHover(ControlId::RotGroupBtn, 4.5f, whiteHover, D2dUI::RgbaColor(255, 255, 255, 0.267f), D2dUI::RgbaColor(255, 255, 255, 0.267f), D2dUI::RgbaColor(255, 255, 255, 0.533f));
    drawBtnHover(ControlId::LensGroupBtn, 4.5f, whiteHover, D2dUI::RgbaColor(255, 255, 255, 0.267f), D2dUI::RgbaColor(255, 255, 255, 0.267f), D2dUI::RgbaColor(255, 255, 255, 0.533f));
    for (ControlId id : {ControlId::PosXBtn, ControlId::PosZBtn, ControlId::PosYBtn,
                         ControlId::PitchBtn, ControlId::YawBtn, ControlId::RollBtn, ControlId::FocalBtn}) {
        drawBtnHover(id, 4.0f, whiteHover, pal.accentHoverBorder, pal.accentPressedBg, pal.accent);
    }
    drawBtnHover(ControlId::GearBtn, 4.0f, subtleHover, pal.accentSubtleBorder, pal.accentPressedBg, pal.accent);
    drawBtnHover(ControlId::NoclipBtn, 4.0f, subtleHover, zeroCol, pal.accentPressedBg, pal.accent);

    br->SetColor(pal.accent);
    const float barR = isLargeScale_ ? 1.75f : 1.5f;
    dc->FillRoundedRectangle(D2D1::RoundedRect(camBarRect_, barR, barR), br);
    dc->DrawText(L"CAM", 3, fmtCam_[sIdx].Get(), camLabelRect_, br);

    auto drawBadge = [&](D2D1_RECT_F r, const std::wstring& txt, D2D1_COLOR_F bg, D2D1_COLOR_F bd, D2D1_COLOR_F fg) {
        const float brRad = isLargeScale_ ? 4.0f : 3.5f;
        br->SetColor(bg);
        dc->FillRoundedRectangle(D2D1::RoundedRect(r, brRad, brRad), br);
        br->SetColor(bd);
        dc->DrawRoundedRectangle(D2D1::RoundedRect(r, brRad, brRad), br, 1.0f);
        br->SetColor(fg);
        dc->DrawText(txt.c_str(), static_cast<UINT32>(txt.size()), fmtBadge_[sIdx].Get(), r, br);
    };
    drawBadge(posBadgeRect_, L"POS", D2dUI::RgbaColor(97, 175, 239, 0.133f), D2dUI::RgbaColor(97, 175, 239, 0.333f), D2dUI::HexColor(0x61AFEF));
    drawBadge(rotBadgeRect_, L"ROT", pal.accentSubtle, pal.accentSubtleBorder, pal.accent);
    drawBadge(lensBadgeRect_, str.hudFocal, D2dUI::RgbaColor(112, 221, 180, 0.133f), D2dUI::RgbaColor(112, 221, 180, 0.333f), D2dUI::HexColor(0x70DDB4));

    br->SetColor(D2dUI::HexColor(0x8F96A0));
    auto drawLbl = [&](D2D1_RECT_F r, const wchar_t* s) {
        dc->DrawText(s, 1, fmtAxis_[sIdx].Get(), r, br);
    };
    drawLbl(lblXRect_, L"X");
    drawLbl(lblZRect_, L"Z");
    drawLbl(lblY1Rect_, L"Y");
    drawLbl(lblPRect_, L"P");
    drawLbl(lblY2Rect_, L"Y");
    drawLbl(lblRRect_, L"R");

    br->SetColor(D2dUI::HexColor(0xF9F9FA));
    auto drawVal = [&](ControlId id, const std::wstring& txt) {
        for (const auto& z : hitZones_) {
            if (z.id == id) {
                dc->DrawText(txt.c_str(), static_cast<UINT32>(txt.size()), fmtMono_[sIdx].Get(), z.rect, br);
                break;
            }
        }
    };
    drawVal(ControlId::PosXBtn, formatted_.posX);
    drawVal(ControlId::PosZBtn, formatted_.posZ);
    drawVal(ControlId::PosYBtn, formatted_.posY);
    drawVal(ControlId::PitchBtn, formatted_.pitch);
    drawVal(ControlId::YawBtn, formatted_.yaw);
    drawVal(ControlId::RollBtn, formatted_.roll);
    drawVal(ControlId::FocalBtn, formatted_.focal);

    br->SetColor(D2dUI::HexColor(0x727C89));
    dc->DrawLine(D2D1::Point2F(bracketLRect_.right, bracketLRect_.top + 0.75f), D2D1::Point2F(bracketLRect_.left + 1.0f, bracketLRect_.top + 0.75f), br, 1.5f, roundStroke_.Get());
    dc->DrawLine(D2D1::Point2F(bracketLRect_.left + 1.0f, bracketLRect_.top + 0.75f), D2D1::Point2F(bracketLRect_.left + 1.0f, bracketLRect_.bottom - 0.75f), br, 1.5f, roundStroke_.Get());
    dc->DrawLine(D2D1::Point2F(bracketLRect_.left + 1.0f, bracketLRect_.bottom - 0.75f), D2D1::Point2F(bracketLRect_.right, bracketLRect_.bottom - 0.75f), br, 1.5f, roundStroke_.Get());

    dc->DrawLine(D2D1::Point2F(bracketRRect_.left, bracketRRect_.top + 0.75f), D2D1::Point2F(bracketRRect_.right - 1.0f, bracketRRect_.top + 0.75f), br, 1.5f, roundStroke_.Get());
    dc->DrawLine(D2D1::Point2F(bracketRRect_.right - 1.0f, bracketRRect_.top + 0.75f), D2D1::Point2F(bracketRRect_.right - 1.0f, bracketRRect_.bottom - 0.75f), br, 1.5f, roundStroke_.Get());
    dc->DrawLine(D2D1::Point2F(bracketRRect_.right - 1.0f, bracketRRect_.bottom - 0.75f), D2D1::Point2F(bracketRRect_.left, bracketRRect_.bottom - 0.75f), br, 1.5f, roundStroke_.Get());

    gearMorph_.Draw(dc, d2d_, br, roundStroke_.Get(), gearIconRect_, isLargeScale_ ? 2.0f : 1.9f, pal);
    br->SetColor(pal.accent);
    dc->DrawText(formatted_.gearText.c_str(), static_cast<UINT32>(formatted_.gearText.size()), fmtGear_[sIdx].Get(), gearValRect_, br);

    if (state_.telemetry.inPhotography) {
        const float noclipT = static_cast<float>(std::clamp(noclipSpring_.x, 0.0, 1.0));
        const D2D1_COLOR_F noclipCol = LerpColor(D2dUI::HexColor(0x71767E), D2dUI::HexColor(0x52C41A), noclipT);
        if (auto cubeGeo = noclipMorph_.BuildCombinedGeometry(d2d_)) {
            D2D1_MATRIX_3X2_F prev{};
            dc->GetTransform(&prev);
            const float sc = (noclipIconRect_.right - noclipIconRect_.left) / 24.0f;
            dc->SetTransform(
                D2D1::Matrix3x2F::Scale(sc, sc) *
                D2D1::Matrix3x2F::Translation(noclipIconRect_.left, noclipIconRect_.top) *
                prev);
            br->SetColor(noclipCol);
            dc->DrawGeometry(cubeGeo.Get(), br, 1.5f / sc, roundStroke_.Get());
            dc->SetTransform(prev);
        }
        const std::wstring noclipLabel = state_.noclipEnabled ? L"GHOST" : L"SOLID";
        br->SetColor(noclipCol);
        dc->DrawText(noclipLabel.c_str(), static_cast<UINT32>(noclipLabel.size()), fmtNoclip_[sIdx].Get(), noclipBadgeRect_, br);
    }

    auto drawRoundBtn = [&](ControlId id, ID2D1Geometry* geo, float iconSize, D2D1_COLOR_F hovBg, D2D1_COLOR_F iconIdle, D2D1_COLOR_F iconHov, float strokeW) {
        for (const auto& z : hitZones_) {
            if (z.id != id) continue;
            const bool hov = (hoverId_ == id);
            const bool prs = (pressedId_ == id);
            if (prs || hov) {
                br->SetColor(prs ? D2dUI::RgbaColor(255, 255, 255, 0.251f) : hovBg);
                const float r = (z.rect.right - z.rect.left) * 0.5f;
                dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F((z.rect.left + z.rect.right) * 0.5f, (z.rect.top + z.rect.bottom) * 0.5f), r, r), br);
            }
            if (geo) {
                D2D1_MATRIX_3X2_F prev{};
                dc->GetTransform(&prev);
                const float cx = (z.rect.left + z.rect.right) * 0.5f;
                const float cyBtn = (z.rect.top + z.rect.bottom) * 0.5f;
                const float sc = iconSize / 24.0f;
                dc->SetTransform(
                    D2D1::Matrix3x2F::Scale(sc, sc) *
                    D2D1::Matrix3x2F::Translation(cx - iconSize * 0.5f, cyBtn - iconSize * 0.5f) *
                    prev);
                br->SetColor(hov ? iconHov : iconIdle);
                dc->DrawGeometry(geo, br, strokeW / sc, roundStroke_.Get());
                dc->SetTransform(prev);
            }
            break;
        }
    };
    drawRoundBtn(ControlId::TuneBtn, geoTune_.Get(), 12.0f, D2dUI::RgbaColor(255, 255, 255, 0.145f), D2dUI::RgbaColor(255, 255, 255, 0.8f), pal.accent, 1.1f);
    drawRoundBtn(ControlId::CloseBtn, geoClose_.Get(), 13.0f, D2dUI::RgbaColor(255, 96, 96, 0.851f), D2dUI::RgbaColor(255, 255, 255, 0.533f), D2dUI::HexColor(0xFFFFFF), 1.4f);

    if (tooltip_.visible && !tooltip_.text.empty() && tooltip_.opacity > 0.01f) {
        const float tw = MeasureWidth(dwrite_, fmtTooltip_.Get(), tooltip_.text) + 16.0f;
        constexpr float th = 22.0f;
        const float minX = pillRect_.left + 8.0f;
        const float maxX = std::max(minX, pillRect_.right - tw - 8.0f);
        const float tx = std::clamp(tooltip_.anchorX - tw * 0.5f, minX, maxX);
        const float slide = (1.0f - tooltip_.opacity) * 4.0f;
        const float ty = tooltip_.anchorY - 8.0f - th + slide;
        const D2D1_RECT_F box = D2D1::RectF(tx, ty, tx + tw, ty + th);
        const float op = tooltip_.opacity;
        br->SetColor(D2dUI::RgbaColor(20, 23, 28, 0.94f * op));
        dc->FillRoundedRectangle(D2D1::RoundedRect(box, 6.0f, 6.0f), br);
        br->SetColor(D2dUI::RgbaColor(255, 255, 255, 0.18f * op));
        dc->DrawRoundedRectangle(D2D1::RoundedRect(box, 6.0f, 6.0f), br, 1.0f);
        br->SetColor(D2dUI::RgbaColor(249, 249, 250, op));
        dc->DrawText(tooltip_.text.c_str(), static_cast<UINT32>(tooltip_.text.size()), fmtTooltip_.Get(), box, br);
    }

    const bool noclipAnim = std::abs(noclipSpring_.x - noclipSpring_.target) > 0.001 || std::abs(noclipSpring_.v) > 0.02;
    const bool tipAnim = tooltip_.visible && tooltip_.opacity < 0.995f;
    return noclipAnim || noclipMorphAnim || gearAnim || tipAnim;
}

const CameraHudView::HitZone* CameraHudView::HitTest(D2D1_POINT_2F pt) const {
    for (const auto& z : hitZones_) {
        if (D2dUI::ContainsPt(z.rect, pt)) {
            return &z;
        }
    }
    return nullptr;
}

void CameraHudView::ShowTooltipForZone(const HitZone* zone) {
    if (!zone || zone->id == ControlId::PillDrag) {
        HideTooltip();
        return;
    }
    const auto& str = GetCameraStrings(state_.locale, state_.telemetry.inPhotography);
    std::wstring text = zone->tooltip;
    if (zone->id == ControlId::NoclipBtn) {
        text = state_.noclipEnabled ? str.hudBypassOnTooltip : str.hudBypassOffTooltip;
    }
    if (text.empty()) {
        HideTooltip();
        return;
    }
    const float rawCx = (zone->rect.left + zone->rect.right) * 0.5f;
    const float minCx = pillRect_.left + 44.0f;
    const float maxCx = pillRect_.right - 44.0f;
    const float clampedX = (minCx < maxCx) ? std::clamp(rawCx, minCx, maxCx) : rawCx;
    const float y = pillRect_.top;
    if (!tooltip_.visible || tooltip_.text != text || std::abs(tooltip_.anchorX - clampedX) > 1.0f) {
        tooltip_.visible = true;
        tooltip_.text = std::move(text);
        tooltip_.anchorX = clampedX;
        tooltip_.anchorY = y;
        tooltip_.opacity = 0.0f;
        tooltip_.animStart = std::chrono::steady_clock::now();
    }
}

void CameraHudView::HideTooltip() {
    if (tooltip_.visible) {
        tooltip_.visible = false;
        tooltip_.opacity = 0.0f;
    }
}

void CameraHudView::UpdateHover(D2D1_POINT_2F pt) {
    const HitZone* zone = HitTest(pt);
    const ControlId nextId = zone ? zone->id : ControlId::None;
    const bool hoverChanged = (hoverId_ != nextId);
    hoverId_ = nextId;
    const bool prevTipVis = tooltip_.visible;
    const std::wstring prevTipText = tooltip_.text;
    ShowTooltipForZone(zone);
    if (hoverChanged || prevTipVis != tooltip_.visible || prevTipText != tooltip_.text) {
        RequestRender();
    }
}

void CameraHudView::DispatchReset(CameraHost::ControlCommand cmd) const {
    cmd.masterSpeed = (state_.telemetry.masterSpeed > 0.0f) ? state_.telemetry.masterSpeed : 1.0f;
    cmd.horizontalScale = state_.horizontalScale;
    cmd.verticalScale = state_.verticalScale;
    cmd.rotationScale = state_.rotationScale;
    cmd.tiltScale = state_.tiltScale;
    cmd.sprintMultiplier = (state_.telemetry.sprintMultiplier > 0.0f) ? state_.telemetry.sprintMultiplier : 3.5f;
    cmd.tiltAngle = cmd.resetRoll ? 0.0f : state_.telemetry.tiltAngle;
    cmd.noclipEnabled = state_.noclipEnabled;
    if (callbacks_.onCommand) {
        callbacks_.onCommand(cmd);
    }
}

bool CameraHudView::HandleInput(HWND, UINT msg, WPARAM wParam, LPARAM, D2D1_POINT_2F ptDip) {
    if (msg == WM_MOUSEMOVE) {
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
        HideTooltip();
        RequestRender();
        return true;
    }
    if (msg == WM_CAPTURECHANGED) {
        pendingDrag_ = false;
        pressedId_ = ControlId::None;
        RequestRender();
        return true;
    }
    if (msg == WM_LBUTTONDOWN) {
        const HitZone* zone = HitTest(ptDip);
        if (!zone) return false;
        if (zone->id == ControlId::PillDrag) {
            pendingDrag_ = true;
            dragDownPt_ = ptDip;
            return true;
        }
        pressedId_ = zone->id;
        RequestRender();
        return true;
    }
    if (msg == WM_LBUTTONUP) {
        pendingDrag_ = false;
        const ControlId clicked = pressedId_;
        pressedId_ = ControlId::None;
        const HitZone* zone = HitTest(ptDip);
        if (zone && zone->id == clicked) {
            CameraHost::ControlCommand resetCmd{};
            switch (clicked) {
            case ControlId::ScaleBtn:
                isLargeScale_ = !isLargeScale_;
                HideTooltip();
                layoutDirty_ = true;
                RebuildLayout();
                NotifyLayoutChanged();
                break;
            case ControlId::PosGroupBtn:
                resetCmd.resetPosX = resetCmd.resetPosZ = resetCmd.resetHeight = true;
                DispatchReset(resetCmd);
                break;
            case ControlId::PosXBtn:
                resetCmd.resetPosX = true;
                DispatchReset(resetCmd);
                break;
            case ControlId::PosZBtn:
                resetCmd.resetPosZ = true;
                DispatchReset(resetCmd);
                break;
            case ControlId::PosYBtn:
                resetCmd.resetHeight = true;
                DispatchReset(resetCmd);
                break;
            case ControlId::RotGroupBtn:
                resetCmd.resetPitch = resetCmd.resetYaw = resetCmd.resetRoll = true;
                DispatchReset(resetCmd);
                break;
            case ControlId::PitchBtn:
                resetCmd.resetPitch = true;
                DispatchReset(resetCmd);
                break;
            case ControlId::YawBtn:
                resetCmd.resetYaw = true;
                DispatchReset(resetCmd);
                break;
            case ControlId::RollBtn:
                resetCmd.resetRoll = true;
                DispatchReset(resetCmd);
                break;
            case ControlId::LensGroupBtn:
            case ControlId::FocalBtn:
                resetCmd.resetFocal = true;
                DispatchReset(resetCmd);
                break;
            case ControlId::GearBtn: {
                const float nextSpeed = CycleNextGearSpeed(state_.horizontalScale);
                state_.horizontalScale = nextSpeed;
                state_.verticalScale = nextSpeed;
                state_.rotationScale = nextSpeed;
                state_.tiltScale = nextSpeed;
                formatted_ = BuildFormatted();
                gearMorph_.SetPreset(d2d_, formatted_.gearPreset);
                DispatchReset({});
                break;
            }
            case ControlId::NoclipBtn:
                state_.noclipEnabled = !state_.noclipEnabled;
                noclipSpring_.AnimateTo(state_.noclipEnabled ? 1.0 : 0.0);
                noclipMorph_.SetTarget(state_.noclipEnabled);
                DispatchReset({});
                ShowTooltipForZone(zone);
                break;
            case ControlId::TuneBtn:
                if (callbacks_.onOpenControls) callbacks_.onOpenControls();
                break;
            case ControlId::CloseBtn:
                HideTooltip();
                if (callbacks_.onClose) callbacks_.onClose();
                break;
            default:
                break;
            }
        }
        RequestRender();
        return true;
    }
    if (msg == WM_KEYDOWN) {
        if (wParam == 'N' && state_.telemetry.inPhotography) {
            state_.noclipEnabled = !state_.noclipEnabled;
            noclipSpring_.AnimateTo(state_.noclipEnabled ? 1.0 : 0.0);
            noclipMorph_.SetTarget(state_.noclipEnabled);
            DispatchReset({});
            RequestRender();
            return true;
        }
        if (wParam == VK_F8) {
            if (callbacks_.onOpenControls) callbacks_.onOpenControls();
            return true;
        }
        if (wParam == VK_ESCAPE) {
            HideTooltip();
            if (callbacks_.onClose) callbacks_.onClose();
            return true;
        }
    }
    return false;
}

void CameraHudView::CollectHitRects(std::vector<D2D1_RECT_F>& outHitRects) const {
    outHitRects.clear();
    outHitRects.push_back(pillRect_);
}

void CameraHudView::OnWindowDeactivated() {
    hoverId_ = ControlId::None;
    pressedId_ = ControlId::None;
    pendingDrag_ = false;
    HideTooltip();
    RequestRender();
}

void CameraHudView::RequestRender() const {
    if (requestRender_) requestRender_();
}

void CameraHudView::NotifyLayoutChanged() const {
    if (onLayoutChanged_) onLayoutChanged_();
}

} // namespace CameraUI
