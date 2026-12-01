/**
 * @file view.cpp
 * @brief Direct2D renderer and interaction controller for the OutGame footer tuning panel (F6).
 *
 * Key Mechanisms:
 * - Shared D2D Primitives: Reuses D2dUI card shell, toggle switch, slider, reset badge,
 *   action buttons, tooltip/toast/context-menu overlays, brush cache, and text-edit state.
 * - Scheme-A Elastic Push-Lever NumericStepper: Inset borderless capsule pill driven by a
 *   spring solver (tanh-damped ±6px travel, directional squash/stretch, click-to-reset pulse)
 *   paired with inline keyboard text editing, mouse-wheel, and hold-to-repeat spin buttons.
 */

#include "view/footer/view.hpp"
#include "view/common/svg_path.hpp"

#include <algorithm>
#include <cmath>
#include <cwchar>

namespace FooterUI {
namespace {

constexpr float kCardWidth = 425.0f;
constexpr float kCardLeft = 17.5f;
constexpr float kCardTop = 28.0f;
constexpr float kSpinHoldDelayMs = 300.0f;
constexpr float kSpinRepeatIntervalMs = 60.0f;

constexpr char kCloseIconD[] = "M 0,0 L 12,12 M 12,0 L 0,12";
constexpr char kSpinUpD[] = "M 0.5,3 L 3.25,0.6 L 6,3";
constexpr char kSpinDownD[] = "M 0.5,0.5 L 3.25,2.9 L 6,0.5";

bool HasGroupGlobalOverride(const Config::FooterData& d) {
    constexpr Config::FooterData def{};
    return std::abs(d.gather - def.gather) > 0.005f ||
        std::abs(d.scale - def.scale) > 0.005f ||
        std::abs(d.gap - def.gap) > 0.5f ||
        std::abs(d.y - def.y) > 0.5f;
}

bool HasGroupLeftOverride(const Config::FooterData& d) {
    constexpr Config::FooterData def{};
    return std::abs(d.leftX - def.leftX) > 0.5f ||
        std::abs(d.leftY - def.leftY) > 0.5f ||
        std::abs(d.leftScale - def.leftScale) > 0.005f;
}

bool HasGroupRightOverride(const Config::FooterData& d) {
    constexpr Config::FooterData def{};
    return std::abs(d.rightX - def.rightX) > 0.5f ||
        std::abs(d.rightY - def.rightY) > 0.5f ||
        std::abs(d.rightScale - def.rightScale) > 0.005f;
}

} // namespace

FooterView::FooterView(ID2D1Factory1* d2d, IDWriteFactory* dwrite)
    : d2d_(d2d), dwrite_(dwrite)
{
    cursorArrow_ = LoadCursorW(nullptr, IDC_ARROW);
    cursorSizeWe_ = LoadCursorW(nullptr, IDC_SIZEWE);
    cursorIBeam_ = LoadCursorW(nullptr, IDC_IBEAM);

    EnsureResources();

    toggleSpring_.stiffness = 420.0;
    toggleSpring_.damping = 28.0;
    toggleSpring_.SnapTo(state_.data.enabled ? 1.0 : 0.0);

    for (auto& rt : steppers_) {
        rt.pillSpring.stiffness = 380.0;
        rt.pillSpring.damping = 22.0;
        rt.pillSpring.SnapTo(0.0);
    }

    lastTickTime_ = std::chrono::steady_clock::now();
    RebuildLayout();
}

void FooterView::EnsureResources() {
    if (!d2d_ || !dwrite_) return;
    if (!fmtTitle17Semi_) {
        const wchar_t* uiFont = L"Microsoft YaHei UI";
        const wchar_t* segoe = L"Segoe UI";
        const wchar_t* monoFont = L"Consolas";
        fmtTitle17Semi_ = D2dUI::MakeFont(dwrite_, uiFont, 17.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        fmtBadge11Semi_ = D2dUI::MakeFont(dwrite_, segoe, 11.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtDirty10Semi_ = D2dUI::MakeFont(dwrite_, uiFont, 10.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtEnable11_5_ = D2dUI::MakeFont(dwrite_, uiFont, 11.5f, DWRITE_FONT_WEIGHT_NORMAL);
        fmtTab12Semi_ = D2dUI::MakeFont(dwrite_, uiFont, 12.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtGroupReset11_5_ = D2dUI::MakeFont(dwrite_, uiFont, 11.5f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtLabel13Semi_ = D2dUI::MakeFont(dwrite_, uiFont, 13.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        fmtResetBadge11_5Semi_ = D2dUI::MakeFont(dwrite_, segoe, 11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtSubheader11_ = D2dUI::MakeFont(dwrite_, uiFont, 11.0f, DWRITE_FONT_WEIGHT_NORMAL);
        fmtPillLabel11_5Semi_ = D2dUI::MakeFont(dwrite_, uiFont, 11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtStepperInput13_ = D2dUI::MakeFont(dwrite_, monoFont, 13.0f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_TRAILING);
        fmtUnit11_ = D2dUI::MakeFont(dwrite_, segoe, 11.0f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtAction13Semi_ = D2dUI::MakeFont(dwrite_, uiFont, 13.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtAction13_ = D2dUI::MakeFont(dwrite_, uiFont, 13.0f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtToast12Semi_ = D2dUI::MakeFont(dwrite_, uiFont, 12.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtTooltip11_ = D2dUI::MakeFont(dwrite_, uiFont, 11.0f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtMenu12_5_ = D2dUI::MakeFont(dwrite_, uiFont, 12.5f, DWRITE_FONT_WEIGHT_NORMAL);
    }

    if (!geoClose_) {
        geoClose_ = D2dUI::CreateGeometryFromSvgPath(d2d_, kCloseIconD);
        geoSpinUp_ = D2dUI::CreateGeometryFromSvgPath(d2d_, kSpinUpD);
        geoSpinDown_ = D2dUI::CreateGeometryFromSvgPath(d2d_, kSpinDownD);
        roundStroke_ = D2dUI::MakeRoundStrokeStyle(d2d_);
    }
}

void FooterView::SetState(const FooterState& next) {
    const Config::FooterData clamped = ClampFooterData(next.data);
    const bool prevEnabled = state_.data.enabled;
    const bool localeChanged = state_.locale != next.locale;

    state_ = next;
    state_.data = clamped;
    state_.saved = ClampFooterData(next.saved);

    if (prevEnabled != state_.data.enabled) {
        toggleSpring_.AnimateTo(state_.data.enabled ? 1.0 : 0.0);
    }
    if (localeChanged || prevEnabled != state_.data.enabled) {
        layoutDirty_ = true;
    }

    BuildTabDescriptors();
    for (size_t i = 0; i < activeSteppers_.size() && i < steppers_.size(); ++i) {
        if (!steppers_[i].edit.focused) {
            steppers_[i].edit.text = FormatIntPx(activeSteppers_[i].value);
        }
    }
    if (layoutDirty_) {
        RebuildLayout();
        NotifyLayoutChanged();
    }
    RequestRender();
}

float FooterView::ReadSliderField(int fieldIndex) const {
    switch (fieldIndex) {
    case 0: return state_.data.gather;
    case 1: return state_.data.scale;
    case 2: return state_.data.leftScale;
    case 3: return state_.data.rightScale;
    default: return 1.0f;
    }
}

void FooterView::WriteSliderField(int fieldIndex, float value) {
    switch (fieldIndex) {
    case 0: state_.data.gather = std::clamp(value, 0.80f, 2.00f); break;
    case 1: state_.data.scale = std::clamp(value, 0.40f, 1.60f); break;
    case 2: state_.data.leftScale = std::clamp(value, 0.50f, 1.50f); break;
    case 3: state_.data.rightScale = std::clamp(value, 0.50f, 1.50f); break;
    default: break;
    }
}

float FooterView::ReadStepperField(int fieldIndex) const {
    switch (fieldIndex) {
    case 0: return state_.data.gap;
    case 1: return state_.data.y;
    case 2: return state_.data.leftX;
    case 3: return state_.data.leftY;
    case 4: return state_.data.rightX;
    case 5: return state_.data.rightY;
    default: return 0.0f;
    }
}

void FooterView::WriteStepperField(int fieldIndex, float value) {
    const float clamped = std::clamp(std::round(value), -500.0f, 500.0f);
    switch (fieldIndex) {
    case 0: state_.data.gap = clamped; break;
    case 1: state_.data.y = clamped; break;
    case 2: state_.data.leftX = clamped; break;
    case 3: state_.data.leftY = clamped; break;
    case 4: state_.data.rightX = clamped; break;
    case 5: state_.data.rightY = clamped; break;
    default: break;
    }
}

void FooterView::BuildTabDescriptors() {
    const auto& str = GetFooterStrings(state_.locale);
    constexpr Config::FooterData def{};
    activeSliders_.clear();
    activeSteppers_.clear();

    if (activeTab_ == FooterTab::Global) {
        activeSliders_.push_back({str.gather, state_.data.gather, def.gather, 0.80f, 2.00f, 0.01f, 0.05f, 0});
        activeSliders_.push_back({str.scale, state_.data.scale, def.scale, 0.40f, 1.60f, 0.01f, 0.05f, 1});
        activeSteppers_.push_back({str.gap, state_.data.gap, def.gap, -500.0f, 500.0f, 10.0f, 50.0f, 1.0f, 0});
        activeSteppers_.push_back({str.y, state_.data.y, def.y, -500.0f, 500.0f, 10.0f, 50.0f, 1.0f, 1});
    } else if (activeTab_ == FooterTab::Left) {
        activeSteppers_.push_back({str.leftX, state_.data.leftX, def.leftX, -500.0f, 500.0f, 10.0f, 50.0f, 1.0f, 2});
        activeSteppers_.push_back({str.leftY, state_.data.leftY, def.leftY, -500.0f, 500.0f, 10.0f, 50.0f, 1.0f, 3});
        activeSliders_.push_back({str.leftScale, state_.data.leftScale, def.leftScale, 0.50f, 1.50f, 0.01f, 0.05f, 2});
    } else {
        activeSteppers_.push_back({str.rightX, state_.data.rightX, def.rightX, -500.0f, 500.0f, 10.0f, 50.0f, 1.0f, 4});
        activeSteppers_.push_back({str.rightY, state_.data.rightY, def.rightY, -500.0f, 500.0f, 10.0f, 50.0f, 1.0f, 5});
        activeSliders_.push_back({str.rightScale, state_.data.rightScale, def.rightScale, 0.50f, 1.50f, 0.01f, 0.05f, 3});
    }
}

void FooterView::RebuildLayout() {
    EnsureResources();
    BuildTabDescriptors();
    layoutDirty_ = false;
    hitZones_.clear();

    const auto& str = GetFooterStrings(state_.locale);
    constexpr float padX = 18.0f;
    constexpr float padTop = 14.0f;
    const float innerL = kCardLeft + padX;
    const float innerR = kCardLeft + kCardWidth - padX;
    float y = kCardTop + padTop;

    // 1. Compact Header Bar (36px)
    const float headerMidY = y + 18.0f;
    const float titleW = D2dUI::MeasureWidth(dwrite_, fmtTitle17Semi_.Get(), str.headerTitle);
    headerTitleRect_ = D2D1::RectF(innerL, y, innerL + titleW, y + 36.0f);

    const float f6W = D2dUI::MeasureWidth(dwrite_, fmtBadge11Semi_.Get(), str.headerSubtitle) + 12.0f;
    f6BadgeRect_ = D2D1::RectF(headerTitleRect_.right + 8.0f, headerMidY - 9.0f, headerTitleRect_.right + 8.0f + f6W, headerMidY + 9.0f);

    const float dirtyW = D2dUI::MeasureWidth(dwrite_, fmtDirty10Semi_.Get(), str.dirtyBadge) + 12.0f;
    dirtyPillRect_ = D2D1::RectF(f6BadgeRect_.right + 6.0f, headerMidY - 8.5f, f6BadgeRect_.right + 6.0f + dirtyW, headerMidY + 8.5f);

    const D2D1_RECT_F closeBtnR = D2D1::RectF(innerR - 28.0f, headerMidY - 14.0f, innerR, headerMidY + 14.0f);

    enableToggleRect_ = D2D1::RectF(closeBtnR.left - 8.0f - 44.0f, headerMidY - 11.0f, closeBtnR.left - 8.0f, headerMidY + 11.0f);
    const float enableLabelW = D2dUI::MeasureWidth(dwrite_, fmtEnable11_5_.Get(), str.masterEnabled);
    enableLabelRect_ = D2D1::RectF(enableToggleRect_.left - 6.0f - enableLabelW, y, enableToggleRect_.left - 6.0f, y + 36.0f);

    y += 36.0f + 14.0f;

    // 2. Segmented Tab Bar + Quick Group Reset (34px row)
    const float resetBtnW = std::max(64.0f, D2dUI::MeasureWidth(dwrite_, fmtGroupReset11_5_.Get(), str.resetGroupBtn) + 20.0f);
    groupResetBtnRect_ = D2D1::RectF(innerR - resetBtnW, y + 2.0f, innerR, y + 32.0f);
    segTrackRect_ = D2D1::RectF(innerL, y, groupResetBtnRect_.left - 8.0f, y + 34.0f);

    const float segInnerL = segTrackRect_.left + 3.0f;
    const float segInnerW = (segTrackRect_.right - segTrackRect_.left) - 6.0f;
    constexpr float tabGap = 3.0f;
    const float tabW = (segInnerW - tabGap * 2.0f) / 3.0f;
    const std::array<std::wstring, 3> tabLabels = {str.tabGlobal, str.tabLeft, str.tabRight};
    for (int i = 0; i < 3; ++i) {
        const float tl = segInnerL + static_cast<float>(i) * (tabW + tabGap);
        tabRects_[i] = D2D1::RectF(tl, segTrackRect_.top + 3.0f, tl + tabW, segTrackRect_.bottom - 3.0f);
        tabLabelWidths_[i] = D2dUI::MeasureWidth(dwrite_, fmtTab12Semi_.Get(), tabLabels[i]);
    }

    y += 34.0f + 12.0f;

    // 3. Active Tab Body (min-height 186px, inner horizontal padding 6px)
    const float bodyTop = y;
    const float bodyL = innerL + 6.0f;
    const float bodyR = innerR - 6.0f;
    float cy = bodyTop + 4.0f;

    auto layoutSliderBlock = [&](int sliderIdx) {
        const auto& sp = activeSliders_[sliderIdx];
        const std::wstring valText = FormatFloat2(sp.value);
        const float bw = D2dUI::MeasureWidth(dwrite_, fmtResetBadge11_5Semi_.Get(), valText) + 14.0f;
        sliderBadgeRects_[sliderIdx] = D2D1::RectF(bodyR - bw, cy, bodyR, cy + 20.0f);
        sliderTitleRects_[sliderIdx] = D2D1::RectF(bodyL, cy, sliderBadgeRects_[sliderIdx].left - 8.0f, cy + 20.0f);
        cy += 20.0f + 2.0f;
        sliderRects_[sliderIdx] = D2D1::RectF(bodyL, cy, bodyR, cy + 28.0f);
        cy += 28.0f + 10.0f;
    };

    auto layoutSteppersBlock = [&](float extraBottomSpace) {
        cy += 2.0f;
        fineTuneSubheaderRect_ = D2D1::RectF(bodyL, cy, bodyR, cy + 14.0f);
        cy += 14.0f + 6.0f;

        constexpr float gridGap = 10.0f;
        const float cellW = ((bodyR - bodyL) - gridGap) * 0.5f;
        for (size_t i = 0; i < activeSteppers_.size() && i < steppers_.size(); ++i) {
            const float sl = bodyL + static_cast<float>(i) * (cellW + gridGap);
            const D2D1_RECT_F sr = D2D1::RectF(sl, cy, sl + cellW, cy + 32.0f);
            auto& rt = steppers_[i];
            rt.rect = sr;
            if (!rt.edit.focused) {
                rt.edit.text = FormatIntPx(activeSteppers_[i].value);
            }

            const float pillTextW = D2dUI::MeasureWidth(dwrite_, fmtPillLabel11_5Semi_.Get(), activeSteppers_[i].label);
            const float pillW = std::max(38.0f, pillTextW + 18.0f);
            rt.pillRect = D2D1::RectF(sr.left + 3.0f, sr.top + 3.0f, sr.left + 3.0f + pillW, sr.bottom - 3.0f);

            constexpr float spinColW = 22.0f;
            rt.dividerX = sr.right - spinColW - 1.0f;
            rt.spinUpRect = D2D1::RectF(rt.dividerX + 1.0f, sr.top + 1.0f, sr.right - 1.0f, (sr.top + sr.bottom) * 0.5f);
            rt.spinDownRect = D2D1::RectF(rt.dividerX + 1.0f, (sr.top + sr.bottom) * 0.5f, sr.right - 1.0f, sr.bottom - 1.0f);
            rt.inputRect = D2D1::RectF(rt.pillRect.right + 2.0f, sr.top + 1.0f, rt.dividerX, sr.bottom - 1.0f);
        }
        cy += 32.0f + extraBottomSpace;
    };

    if (activeTab_ == FooterTab::Global) {
        layoutSliderBlock(0);
        layoutSliderBlock(1);
        layoutSteppersBlock(4.0f);
    } else {
        layoutSteppersBlock(14.0f);
        layoutSliderBlock(0);
    }

    const float bodyBottom = std::max(bodyTop + 186.0f, cy + 2.0f);
    tabBodyRect_ = D2D1::RectF(innerL, bodyTop, innerR, bodyBottom);
    y = bodyBottom + 14.0f;

    // 4. Persistent Action Row (34px)
    constexpr float btnsTotalW = 138.0f + 12.0f + 138.0f;
    const float btnsLeft = kCardLeft + (kCardWidth - btnsTotalW) * 0.5f;
    saveBtnRect_ = D2D1::RectF(btnsLeft, y, btnsLeft + 138.0f, y + 34.0f);
    resetAllBtnRect_ = D2D1::RectF(btnsLeft + 150.0f, y, btnsLeft + 288.0f, y + 34.0f);
    y += 34.0f + 18.0f;

    cardRect_ = D2D1::RectF(kCardLeft, kCardTop, kCardLeft + kCardWidth, y);

    if (contextMenu_.visible) {
        hitZones_.push_back({ControlId::ContextCloseItem, contextMenu_.itemRect, -1, L"", false});
    }

    hitZones_.push_back({ControlId::EnableToggle, enableToggleRect_, -1, L"", false});
    hitZones_.push_back({ControlId::CloseBtn, closeBtnR, -1, str.closeTooltip, true});

    if (state_.data.enabled) {
        for (int i = 0; i < 3; ++i) {
            hitZones_.push_back({ControlId::TabBtn, tabRects_[i], i, L"", false});
        }
        hitZones_.push_back({ControlId::GroupResetBtn, groupResetBtnRect_, -1, str.resetGroupTooltip, false});

        for (int i = 0; i < static_cast<int>(activeSliders_.size()); ++i) {
            hitZones_.push_back({ControlId::SliderResetBtn, sliderBadgeRects_[i], i, str.resetTooltip, false});
            hitZones_.push_back({ControlId::SliderTrack, sliderRects_[i], i, L"", false});
        }

        for (int i = 0; i < static_cast<int>(activeSteppers_.size()); ++i) {
            const auto& rt = steppers_[i];
            hitZones_.push_back({ControlId::StepperPill, rt.pillRect, i, str.stepperResetTooltip, false});
            hitZones_.push_back({ControlId::StepperInput, rt.inputRect, i, L"", false});
            hitZones_.push_back({ControlId::StepperSpinUp, rt.spinUpRect, i, L"", false});
            hitZones_.push_back({ControlId::StepperSpinDown, rt.spinDownRect, i, L"", false});
        }
    }

    hitZones_.push_back({ControlId::SaveBtn, saveBtnRect_, -1, str.saveTooltip, false});
    hitZones_.push_back({ControlId::ResetAllBtn, resetAllBtnRect_, -1, str.resetAllTooltip, false});
    hitZones_.push_back({ControlId::CardDrag, cardRect_, -1, L"", false});
}

void FooterView::DrawNumericStepper(
    ID2D1DeviceContext* dc,
    ID2D1SolidColorBrush* br,
    int idx,
    const D2dUI::AccentPalette& pal,
    const FooterStrings& str,
    std::chrono::steady_clock::time_point now) const
{
    if (idx < 0 || idx >= static_cast<int>(activeSteppers_.size())) return;
    const auto& sp = activeSteppers_[idx];
    const auto& rt = steppers_[idx];
    const float bodyAlpha = state_.data.enabled ? 1.0f : 0.38f;

    const bool activeBox = rt.edit.focused || rt.scrubbing;
    br->SetColor(activeBox
        ? D2dUI::HexColor(0x22262B, bodyAlpha)
        : D2dUI::HexColor(0x1C1F22, bodyAlpha));
    dc->FillRoundedRectangle(D2D1::RoundedRect(rt.rect, 7.0f, 7.0f), br);

    D2D1_COLOR_F borderCol = activeBox ? pal.accent : D2dUI::HexColor(0x727C89);
    borderCol.a *= bodyAlpha;
    br->SetColor(borderCol);
    dc->DrawRoundedRectangle(D2D1::RoundedRect(rt.rect, 7.0f, 7.0f), br, 1.2f);

    // Elastic inset borderless push-lever badge clipped to inner box bounds
    const D2D1_RECT_F clipR = D2D1::RectF(rt.rect.left + 1.2f, rt.rect.top + 1.2f, rt.rect.right - 1.2f, rt.rect.bottom - 1.2f);
    dc->PushAxisAlignedClip(clipR, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    {
        D2D1_MATRIX_3X2_F prev{};
        dc->GetTransform(&prev);

        const float springOffset = static_cast<float>(rt.pillSpring.x);
        const float norm = std::clamp(std::abs(springOffset) / 6.0f, 0.0f, 1.0f);
        const float scaleX = 1.0f - norm * 0.075f;
        const float scaleY = 1.0f + norm * 0.055f;
        const float originX = (springOffset >= 0.0f) ? rt.pillRect.right : rt.pillRect.left;
        const float originY = (rt.pillRect.top + rt.pillRect.bottom) * 0.5f;

        dc->SetTransform(
            D2D1::Matrix3x2F::Scale(scaleX, scaleY, D2D1::Point2F(originX, originY)) *
            D2D1::Matrix3x2F::Translation(springOffset, 0.0f) *
            prev);

        const bool pillHov = (hoverId_ == ControlId::StepperPill && hoverIndex_ == idx);
        D2D1_COLOR_F pillBg = rt.scrubbing
            ? pal.accentSubtle
            : (pillHov ? D2dUI::HexColor(0x32373E) : D2dUI::HexColor(0x26292E));
        pillBg.a *= bodyAlpha;
        br->SetColor(pillBg);
        dc->FillRoundedRectangle(D2D1::RoundedRect(rt.pillRect, 5.0f, 5.0f), br);

        br->SetColor(D2dUI::RgbaColor(255, 255, 255, (rt.scrubbing ? 0.08f : 0.045f) * bodyAlpha));
        dc->DrawLine(
            D2D1::Point2F(rt.pillRect.left + 3.0f, rt.pillRect.top + 0.6f),
            D2D1::Point2F(rt.pillRect.right - 3.0f, rt.pillRect.top + 0.6f),
            br, 0.8f);

        br->SetColor(rt.scrubbing
            ? D2dUI::HexColor(0xF9F9FA, bodyAlpha)
            : D2dUI::HexColor(0xCFD1D4, bodyAlpha));
        dc->DrawText(
            sp.label.c_str(),
            static_cast<UINT32>(sp.label.size()),
            fmtPillLabel11_5Semi_.Get(),
            rt.pillRect,
            br);

        if (rt.scrubbing && rt.pushDir != 0) {
            D2D1_COLOR_F chevCol = pal.accent;
            chevCol.a *= 0.9f * bodyAlpha;
            br->SetColor(chevCol);
            const wchar_t* sym = (rt.pushDir < 0) ? L"‹" : L"›";
            const D2D1_RECT_F chevR = (rt.pushDir < 0)
                ? D2D1::RectF(rt.pillRect.left + 1.0f, rt.pillRect.top, rt.pillRect.left + 8.0f, rt.pillRect.bottom)
                : D2D1::RectF(rt.pillRect.right - 8.0f, rt.pillRect.top, rt.pillRect.right - 1.0f, rt.pillRect.bottom);
            dc->DrawText(sym, 1, fmtDirty10Semi_.Get(), chevR, br);
        }

        dc->SetTransform(prev);
    }
    dc->PopAxisAlignedClip();

    const D2D1_RECT_F textR = D2D1::RectF(
        std::max(rt.inputRect.left + 4.0f, rt.pillRect.right + 6.0f),
        rt.inputRect.top,
        rt.dividerX - 20.0f,
        rt.inputRect.bottom);
    const std::wstring displayText = rt.edit.focused ? rt.edit.text : FormatIntPx(sp.value);
    D2dUI::DrawTextEditContents(
        dc, dwrite_, fmtStepperInput13_.Get(), br, rt.edit, displayText, textR, pal.accent, bodyAlpha, now);

    const D2D1_RECT_F unitR = D2D1::RectF(rt.dividerX - 18.0f, rt.rect.top, rt.dividerX - 2.0f, rt.rect.bottom);
    br->SetColor(D2dUI::HexColor(0x7D8691, bodyAlpha));
    dc->DrawText(str.unitPx.c_str(), static_cast<UINT32>(str.unitPx.size()), fmtUnit11_.Get(), unitR, br);

    br->SetColor(D2dUI::HexColor(0x727C89, 0.35f * bodyAlpha));
    dc->DrawLine(
        D2D1::Point2F(rt.dividerX, rt.rect.top + 4.0f),
        D2D1::Point2F(rt.dividerX, rt.rect.bottom - 4.0f),
        br, 1.0f);

    auto drawSpin = [&](D2D1_RECT_F sRect, ControlId cid, ID2D1Geometry* geo, bool isUp) {
        const bool hov = (hoverId_ == cid && hoverIndex_ == idx);
        const bool prs = (pressedId_ == cid && pressedIndex_ == idx);
        if (prs || hov) {
            br->SetColor(D2dUI::RgbaColor(255, 255, 255, (prs ? 0.22f : 0.125f) * bodyAlpha));
            dc->FillRoundedRectangle(D2D1::RoundedRect(sRect, 5.0f, 5.0f), br);
            if (isUp) {
                dc->FillRectangle(D2D1::RectF(sRect.left, (sRect.top + sRect.bottom) * 0.5f, sRect.right, sRect.bottom), br);
            } else {
                dc->FillRectangle(D2D1::RectF(sRect.left, sRect.top, sRect.right, (sRect.top + sRect.bottom) * 0.5f), br);
            }
            dc->FillRectangle(D2D1::RectF(sRect.left, sRect.top, sRect.left + 5.0f, sRect.bottom), br);
        }
        if (geo) {
            D2D1_MATRIX_3X2_F prev{};
            dc->GetTransform(&prev);
            const float cx = (sRect.left + sRect.right) * 0.5f;
            const float cy = (sRect.top + sRect.bottom) * 0.5f;
            dc->SetTransform(D2D1::Matrix3x2F::Translation(cx - 3.25f, cy - 1.75f) * prev);
            br->SetColor((hov || prs)
                ? D2dUI::HexColor(0xF9F9FA, bodyAlpha)
                : D2dUI::HexColor(0xCFD1D4, bodyAlpha));
            dc->DrawGeometry(geo, br, 1.3f, roundStroke_.Get());
            dc->SetTransform(prev);
        }
    };

    drawSpin(rt.spinUpRect, ControlId::StepperSpinUp, geoSpinUp_.Get(), true);
    drawSpin(rt.spinDownRect, ControlId::StepperSpinDown, geoSpinDown_.Get(), false);
}

bool FooterView::Render(ID2D1DeviceContext* dc, D2D1_SIZE_F) {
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

    toggleSpring_.Step(dt);

    bool anyStepperAnim = false;
    for (int i = 0; i < static_cast<int>(activeSteppers_.size()) && i < static_cast<int>(steppers_.size()); ++i) {
        auto& rt = steppers_[i];
        rt.pillSpring.Step(dt);
        if (std::abs(rt.pillSpring.x - rt.pillSpring.target) > 0.02 || std::abs(rt.pillSpring.v) > 0.08) {
            anyStepperAnim = true;
        }
        if (rt.edit.focused) {
            anyStepperAnim = true;
        }
        if (rt.spinHolding && rt.spinDir != 0) {
            anyStepperAnim = true;
            if (D2dUI::ElapsedMs(rt.spinHoldStart, now) >= kSpinHoldDelayMs &&
                D2dUI::ElapsedMs(rt.spinLastRepeat, now) >= kSpinRepeatIntervalMs) {
                rt.spinLastRepeat = now;
                StepStepperBy(i, static_cast<float>(rt.spinDir) * ActiveStepperStep(i, rt.spinShift, rt.spinCtrl), false);
            }
        }
    }

    const auto pal = D2dUI::GetPanelAccentPalette(state_.theme);
    const auto& str = GetFooterStrings(state_.locale);
    auto* br = brushCache_.Get(dc, D2dUI::HexColor(0xFFFFFF));
    if (!br) return false;

    // 1. Main Card Surface
    D2dUI::DrawCardShell(dc, br, cardRect_);

    // 2. Header Title + F6 Badge + Dirty Pill + Enable Switch + Theme + Close
    br->SetColor(D2dUI::HexColor(0xF9F9FA));
    dc->DrawText(str.headerTitle.c_str(), static_cast<UINT32>(str.headerTitle.size()), fmtTitle17Semi_.Get(), headerTitleRect_, br);

    br->SetColor(D2dUI::RgbaColor(255, 255, 255, 0.145f));
    dc->FillRoundedRectangle(D2D1::RoundedRect(f6BadgeRect_, 4.0f, 4.0f), br);
    br->SetColor(D2dUI::HexColor(0xCFD1D4));
    dc->DrawText(str.headerSubtitle.c_str(), static_cast<UINT32>(str.headerSubtitle.size()), fmtBadge11Semi_.Get(), f6BadgeRect_, br);

    if (IsFooterDirty(state_.data, state_.saved)) {
        br->SetColor(pal.accentSubtle);
        dc->FillRoundedRectangle(D2D1::RoundedRect(dirtyPillRect_, 4.0f, 4.0f), br);
        br->SetColor(pal.accentSubtleBorder);
        dc->DrawRoundedRectangle(D2D1::RoundedRect(dirtyPillRect_, 4.0f, 4.0f), br, 1.0f);
        br->SetColor(pal.accent);
        dc->DrawText(str.dirtyBadge.c_str(), static_cast<UINT32>(str.dirtyBadge.size()), fmtDirty10Semi_.Get(), dirtyPillRect_, br);
    }

    br->SetColor(D2dUI::HexColor(0xCFD1D4));
    dc->DrawText(str.masterEnabled.c_str(), static_cast<UINT32>(str.masterEnabled.size()), fmtEnable11_5_.Get(), enableLabelRect_, br);

    D2dUI::DrawToggleSwitch(
        dc, br, enableToggleRect_, toggleSpring_.x,
        hoverId_ == ControlId::EnableToggle, pressedId_ == ControlId::EnableToggle);

    for (const auto& z : hitZones_) {
        if (z.id != ControlId::CloseBtn) continue;
        const bool hov = (hoverId_ == z.id);
        const bool prs = (pressedId_ == z.id);
        if (prs || hov) {
            br->SetColor(D2dUI::RgbaColor(255, 255, 255, prs ? 0.208f : 0.125f));
            dc->FillRoundedRectangle(D2D1::RoundedRect(z.rect, 5.0f, 5.0f), br);
        }
        if (geoClose_) {
            D2D1_MATRIX_3X2_F prev{};
            dc->GetTransform(&prev);
            const float cx = (z.rect.left + z.rect.right) * 0.5f;
            const float cy = (z.rect.top + z.rect.bottom) * 0.5f;
            dc->SetTransform(D2D1::Matrix3x2F::Translation(cx - 6.0f, cy - 6.0f) * prev);
            br->SetColor(D2dUI::HexColor(0xF9F9FA));
            dc->DrawGeometry(geoClose_.Get(), br, 1.5f, roundStroke_.Get());
            dc->SetTransform(prev);
        }
    }

    // 3. Segmented Tab Bar + Quick Group Reset
    const float bodyAlpha = state_.data.enabled ? 1.0f : 0.40f;
    br->SetColor(D2dUI::HexColor(0x1B1E22, bodyAlpha));
    dc->FillRoundedRectangle(D2D1::RoundedRect(segTrackRect_, 10.0f, 10.0f), br);
    br->SetColor(D2dUI::RgbaColor(255, 255, 255, 0.08f * bodyAlpha));
    dc->DrawRoundedRectangle(D2D1::RoundedRect(segTrackRect_, 10.0f, 10.0f), br, 1.0f);

    const std::array<std::wstring, 3> tabLabels = {str.tabGlobal, str.tabLeft, str.tabRight};
    const std::array<bool, 3> tabOverrides = {
        HasGroupGlobalOverride(state_.data),
        HasGroupLeftOverride(state_.data),
        HasGroupRightOverride(state_.data),
    };
    for (int i = 0; i < 3; ++i) {
        const bool isAct = (static_cast<int>(activeTab_) == i);
        const bool isHov = (hoverId_ == ControlId::TabBtn && hoverIndex_ == i);
        if (isAct) {
            br->SetColor(D2dUI::HexColor(0x30353B, bodyAlpha));
            dc->FillRoundedRectangle(D2D1::RoundedRect(tabRects_[i], 7.0f, 7.0f), br);
        } else if (isHov) {
            br->SetColor(D2dUI::RgbaColor(255, 255, 255, 0.05f * bodyAlpha));
            dc->FillRoundedRectangle(D2D1::RoundedRect(tabRects_[i], 7.0f, 7.0f), br);
        }

        const float textW = tabLabelWidths_[i];
        const float dotOffset = tabOverrides[i] ? 5.0f : 0.0f;
        D2D1_RECT_F txtR = tabRects_[i];
        txtR.left -= dotOffset;
        txtR.right -= dotOffset;
        br->SetColor(isAct
            ? D2dUI::HexColor(0xF9F9FA, bodyAlpha)
            : D2dUI::HexColor(0xCFD1D4, bodyAlpha));
        dc->DrawText(tabLabels[i].c_str(), static_cast<UINT32>(tabLabels[i].size()), fmtTab12Semi_.Get(), txtR, br);

        if (tabOverrides[i]) {
            const float dotCx = (tabRects_[i].left + tabRects_[i].right) * 0.5f + textW * 0.5f + 4.0f;
            const float dotCy = (tabRects_[i].top + tabRects_[i].bottom) * 0.5f;
            D2D1_COLOR_F dotCol = pal.accent;
            dotCol.a *= bodyAlpha;
            br->SetColor(dotCol);
            dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dotCx, dotCy), 2.5f, 2.5f), br);
        }
    }

    {
        const bool hov = (hoverId_ == ControlId::GroupResetBtn);
        const bool prs = (pressedId_ == ControlId::GroupResetBtn);
        br->SetColor(prs
            ? D2dUI::HexColor(0x202326, bodyAlpha)
            : (hov ? D2dUI::HexColor(0x292D32, bodyAlpha) : D2dUI::HexColor(0x1C1F22, bodyAlpha)));
        dc->FillRoundedRectangle(D2D1::RoundedRect(groupResetBtnRect_, 8.0f, 8.0f), br);
        D2D1_COLOR_F bCol = hov ? pal.accent : D2dUI::HexColor(0x4C545C);
        bCol.a *= bodyAlpha;
        br->SetColor(bCol);
        dc->DrawRoundedRectangle(D2D1::RoundedRect(groupResetBtnRect_, 8.0f, 8.0f), br, 1.0f);
        br->SetColor(hov ? D2dUI::HexColor(0xF9F9FA, bodyAlpha) : D2dUI::HexColor(0xCFD1D4, bodyAlpha));
        dc->DrawText(str.resetGroupBtn.c_str(), static_cast<UINT32>(str.resetGroupBtn.size()), fmtGroupReset11_5_.Get(), groupResetBtnRect_, br);
    }

    // 4. Active Tab Body (Sliders + Steppers)
    const float contentAlpha = state_.data.enabled ? 1.0f : 0.38f;
    for (int i = 0; i < static_cast<int>(activeSliders_.size()); ++i) {
        const auto& sp = activeSliders_[i];
        br->SetColor(D2dUI::HexColor(0xF9F9FA, contentAlpha));
        dc->DrawText(sp.label.c_str(), static_cast<UINT32>(sp.label.size()), fmtLabel13Semi_.Get(), sliderTitleRects_[i], br);

        D2dUI::DrawResetBadge(
            dc, br, fmtResetBadge11_5Semi_.Get(), sliderBadgeRects_[i], FormatFloat2(sp.value),
            hoverId_ == ControlId::SliderResetBtn && hoverIndex_ == i,
            pressedId_ == ControlId::SliderResetBtn && pressedIndex_ == i,
            pal.accent, contentAlpha);

        const float ratio = (sp.value - sp.minValue) / std::max(0.001f, sp.maxValue - sp.minValue);
        D2dUI::DrawModernSlider(
            dc, br, sliderRects_[i], ratio, draggingSlider_ == i, pal.accent, contentAlpha);
    }

    br->SetColor(D2dUI::HexColor(0xCFD1D4, contentAlpha));
    dc->DrawText(str.positionFineTune.c_str(), static_cast<UINT32>(str.positionFineTune.size()), fmtSubheader11_.Get(), fineTuneSubheaderRect_, br);

    for (int i = 0; i < static_cast<int>(activeSteppers_.size()); ++i) {
        DrawNumericStepper(dc, br, i, pal, str, now);
    }

    // 5. Persistent Action Buttons
    D2dUI::DrawActionButtons(
        dc, br, fmtAction13Semi_.Get(), fmtAction13_.Get(),
        saveBtnRect_, resetAllBtnRect_, str.saveBtn, str.resetBtn,
        hoverId_ == ControlId::SaveBtn, pressedId_ == ControlId::SaveBtn,
        hoverId_ == ControlId::ResetAllBtn, pressedId_ == ControlId::ResetAllBtn,
        pal.accent);

    // 6. Floating Overlays (Toast, Context Menu, Tooltip)
    const bool toastAnim = toast_.StepAndDraw(dc, dwrite_, fmtToast12Semi_.Get(), br, cardRect_, now);
    contextMenu_.Draw(dc, br, fmtMenu12_5_.Get(), str.contextClose, hoverId_ == ControlId::ContextCloseItem);
    const bool tipAnim = tooltip_.StepAndDraw(dc, dwrite_, fmtTooltip11_.Get(), br, kCanvasWidth, now);

    const bool toggleAnim = std::abs(toggleSpring_.x - toggleSpring_.target) > 0.001 || std::abs(toggleSpring_.v) > 0.02;
    return toggleAnim || anyStepperAnim || tipAnim || toastAnim;
}

const FooterView::HitZone* FooterView::HitTest(D2D1_POINT_2F pt) const {
    for (const auto& z : hitZones_) {
        if (D2dUI::ContainsPt(z.rect, pt)) {
            return &z;
        }
    }
    return nullptr;
}

void FooterView::ShowTooltipForZone(const HitZone* zone) {
    if (!zone || zone->tooltip.empty()) {
        tooltip_.Hide();
        return;
    }
    tooltip_.Show(zone->tooltip, zone->rect, kCanvasWidth, zone->tooltipBottom);
}

void FooterView::HideTooltip() {
    tooltip_.Hide();
}

void FooterView::UpdateHover(D2D1_POINT_2F pt) {
    const HitZone* zone = HitTest(pt);
    const ControlId nextId = zone ? zone->id : ControlId::None;
    const int nextIndex = zone ? zone->index : -1;
    const bool hoverChanged = (hoverId_ != nextId || hoverIndex_ != nextIndex);
    hoverId_ = nextId;
    hoverIndex_ = nextIndex;

    const bool prevTipVis = tooltip_.visible;
    const std::wstring prevTipText = tooltip_.text;
    ShowTooltipForZone(zone);
    if (hoverChanged || prevTipVis != tooltip_.visible || prevTipText != tooltip_.text) {
        RequestRender();
    }
}

void FooterView::TriggerToast(const std::wstring& message) {
    toast_.Trigger(message);
    RequestRender();
}

void FooterView::OpenContextMenu(D2D1_POINT_2F pt) {
    contextMenu_.Open(pt, kCanvasWidth, kCanvasHeight);
    RebuildLayout();
    NotifyLayoutChanged();
    RequestRender();
}

void FooterView::CloseContextMenu() {
    if (!contextMenu_.Close()) return;
    RebuildLayout();
    NotifyLayoutChanged();
    RequestRender();
}

void FooterView::DispatchChange() const {
    if (callbacks_.onChange) {
        callbacks_.onChange(state_.data);
    }
}

void FooterView::ResetActiveGroup() {
    constexpr Config::FooterData def{};
    if (activeTab_ == FooterTab::Global) {
        state_.data.gather = def.gather;
        state_.data.scale = def.scale;
        state_.data.gap = def.gap;
        state_.data.y = def.y;
    } else if (activeTab_ == FooterTab::Left) {
        state_.data.leftX = def.leftX;
        state_.data.leftY = def.leftY;
        state_.data.leftScale = def.leftScale;
    } else {
        state_.data.rightX = def.rightX;
        state_.data.rightY = def.rightY;
        state_.data.rightScale = def.rightScale;
    }
    BlurAllSteppers(false);
    BuildTabDescriptors();
    RebuildLayout();
    NotifyLayoutChanged();
    DispatchChange();
    RequestRender();
}

float FooterView::SliderValueFromX(int sliderIdx, float xDip) const {
    if (sliderIdx < 0 || sliderIdx >= static_cast<int>(activeSliders_.size())) return 1.0f;
    const auto& sp = activeSliders_[sliderIdx];
    const D2D1_RECT_F sr = sliderRects_[sliderIdx];
    const float usable = std::max(1.0f, (sr.right - sr.left) - 26.0f);
    const float rawRatio = std::clamp((xDip - sr.left - 13.0f) / usable, 0.0f, 1.0f);
    return D2dUI::SnapByStep(sp.minValue + rawRatio * (sp.maxValue - sp.minValue), sp.minValue, sp.maxValue, sp.step);
}

void FooterView::ApplySliderValue(int sliderIdx, float val) {
    if (sliderIdx < 0 || sliderIdx >= static_cast<int>(activeSliders_.size())) return;
    auto& sp = activeSliders_[sliderIdx];
    const float snapped = D2dUI::SnapByStep(val, sp.minValue, sp.maxValue, sp.step);
    if (std::abs(ReadSliderField(sp.fieldIndex) - snapped) <= 0.0005f) return;
    WriteSliderField(sp.fieldIndex, snapped);
    BuildTabDescriptors();
    RebuildLayout();
    NotifyLayoutChanged();
    DispatchChange();
    RequestRender();
}

float FooterView::ActiveStepperStep(int stepperIdx, bool shift, bool ctrl) const {
    if (stepperIdx < 0 || stepperIdx >= static_cast<int>(activeSteppers_.size())) return 10.0f;
    const auto& sp = activeSteppers_[stepperIdx];
    if (shift) return sp.fastStep;
    if (ctrl) return sp.preciseStep;
    return sp.step;
}

void FooterView::StepStepperBy(int stepperIdx, float delta, bool requestRender) {
    if (stepperIdx < 0 || stepperIdx >= static_cast<int>(activeSteppers_.size())) return;
    const auto& sp = activeSteppers_[stepperIdx];
    const float cur = ReadStepperField(sp.fieldIndex);
    const float nextVal = std::clamp(std::round(cur + delta), sp.minValue, sp.maxValue);
    if (std::abs(nextVal - cur) <= 0.001f && !steppers_[stepperIdx].edit.focused) return;
    WriteStepperField(sp.fieldIndex, nextVal);
    BuildTabDescriptors();
    const std::wstring nextText = FormatIntPx(nextVal);
    if (steppers_[stepperIdx].edit.focused) {
        steppers_[stepperIdx].edit.BeginFocus(nextText);
    } else {
        steppers_[stepperIdx].edit.text = nextText;
    }
    DispatchChange();
    if (requestRender) {
        RequestRender();
    }
}

int FooterView::EditingStepperIndex() const {
    for (int i = 0; i < static_cast<int>(steppers_.size()); ++i) {
        if (steppers_[i].edit.focused) return i;
    }
    return -1;
}

void FooterView::BeginStepperEdit(int idx) {
    if (idx < 0 || idx >= static_cast<int>(activeSteppers_.size())) return;
    const bool wasEditing = (EditingStepperIndex() >= 0);
    BlurAllSteppers(true, false);
    steppers_[idx].edit.BeginFocus(FormatIntPx(activeSteppers_[idx].value));
    if (!wasEditing && callbacks_.onInputFocus) callbacks_.onInputFocus(true);
    RequestRender();
}

void FooterView::CommitStepperEdit(int idx, bool blurAfter, bool notifyFocusLoss) {
    if (idx < 0 || idx >= static_cast<int>(activeSteppers_.size())) return;
    auto& edit = steppers_[idx].edit;
    const auto& sp = activeSteppers_[idx];
    wchar_t* endPtr = nullptr;
    const double parsed = std::wcstod(edit.text.c_str(), &endPtr);
    if (!edit.text.empty() && endPtr != edit.text.c_str() && *endPtr == L'\0' && std::isfinite(parsed)) {
        const float clamped = std::clamp(static_cast<float>(std::round(parsed)), sp.minValue, sp.maxValue);
        WriteStepperField(sp.fieldIndex, clamped);
        BuildTabDescriptors();
        DispatchChange();
        if (blurAfter) {
            edit.Blur(FormatIntPx(clamped));
        }
    } else if (blurAfter) {
        edit.Blur(FormatIntPx(sp.value));
    }
    if (blurAfter && notifyFocusLoss && EditingStepperIndex() < 0 && callbacks_.onInputFocus) {
        callbacks_.onInputFocus(false);
    }
    RequestRender();
}

void FooterView::CancelStepperEdit(int idx, bool notifyFocusLoss) {
    if (idx < 0 || idx >= static_cast<int>(activeSteppers_.size())) return;
    steppers_[idx].edit.Blur(FormatIntPx(activeSteppers_[idx].value));
    if (notifyFocusLoss && EditingStepperIndex() < 0 && callbacks_.onInputFocus) {
        callbacks_.onInputFocus(false);
    }
    RequestRender();
}

void FooterView::BlurAllSteppers(bool commit, bool notifyFocusLoss) {
    const bool wasEditing = (EditingStepperIndex() >= 0);
    for (int i = 0; i < static_cast<int>(steppers_.size()); ++i) {
        if (!steppers_[i].edit.focused) continue;
        if (commit) {
            CommitStepperEdit(i, true, false);
        } else {
            CancelStepperEdit(i, false);
        }
    }
    if (wasEditing && notifyFocusLoss && EditingStepperIndex() < 0 && callbacks_.onInputFocus) {
        callbacks_.onInputFocus(false);
    }
}

bool FooterView::HandleStepperKeyDown(WPARAM vk) {
    const int idx = EditingStepperIndex();
    if (idx < 0) return false;

    if (vk == VK_RETURN) {
        CommitStepperEdit(idx, true);
        return true;
    }
    if (vk == VK_ESCAPE) {
        CancelStepperEdit(idx);
        return true;
    }

    const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    if (vk == VK_UP) {
        StepStepperBy(idx, ActiveStepperStep(idx, shift, ctrl));
        return true;
    }
    if (vk == VK_DOWN) {
        StepStepperBy(idx, -ActiveStepperStep(idx, shift, ctrl));
        return true;
    }

    bool textChanged = false;
    if (steppers_[idx].edit.HandleNavigationKey(vk, ctrl, textChanged)) {
        if (textChanged) {
            CommitStepperEdit(idx, false);
        } else {
            RequestRender();
        }
        return true;
    }
    return true;
}

bool FooterView::HandleStepperChar(wchar_t ch) {
    const int idx = EditingStepperIndex();
    if (idx < 0) return false;
    auto& edit = steppers_[idx].edit;

    const bool isDigit = (ch >= L'0' && ch <= L'9');
    const bool isMinus = (ch == L'-');
    if (!isDigit && !isMinus) {
        return ch >= 0x20;
    }

    edit.DeleteSelection();
    if (isMinus && (edit.caret != 0 || edit.text.find(L'-') != std::wstring::npos)) {
        return true;
    }
    if (edit.text.size() < 5) {
        edit.text.insert(edit.caret, 1, ch);
        ++edit.caret;
        edit.blinkOrigin = std::chrono::steady_clock::now();
        CommitStepperEdit(idx, false);
    }
    return true;
}

HCURSOR FooterView::QueryCursor(D2D1_POINT_2F ptDip) const {
    if (activeScrubStepper_ >= 0) {
        return cursorSizeWe_;
    }
    const HitZone* zone = HitTest(ptDip);
    if (!zone) return cursorArrow_;
    if (zone->id == ControlId::StepperPill) return cursorSizeWe_;
    if (zone->id == ControlId::StepperInput) return cursorIBeam_;
    return cursorArrow_;
}

bool FooterView::HandleInput(HWND, UINT msg, WPARAM wParam, LPARAM lParam, D2D1_POINT_2F ptDip) {
    if (msg == WM_MOUSEMOVE) {
        if (activeScrubStepper_ >= 0 && activeScrubStepper_ < static_cast<int>(activeSteppers_.size())) {
            auto& rt = steppers_[activeScrubStepper_];
            const auto& sp = activeSteppers_[activeScrubStepper_];
            const float totalDx = ptDip.x - rt.dragStartX;
            if (!rt.didScrub && std::abs(totalDx) >= 3.0f) {
                rt.didScrub = true;
                rt.scrubbing = true;
            }
            if (rt.didScrub) {
                const float deltaX = ptDip.x - rt.lastDragX;
                rt.lastDragX = ptDip.x;

                const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
                const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
                const float baseStep = sp.step > 0.0f ? sp.step : 10.0f;
                float factor = 1.0f;
                if (shift) {
                    factor *= sp.fastStep / baseStep;
                } else if (ctrl) {
                    factor *= sp.preciseStep / baseStep;
                }

                rt.accumValue = std::clamp(rt.accumValue + deltaX * factor, sp.minValue, sp.maxValue);
                const float nextVal = std::round(rt.accumValue);
                WriteStepperField(sp.fieldIndex, nextVal);
                BuildTabDescriptors();
                rt.edit.text = FormatIntPx(nextVal);
                rt.pushDir = (totalDx > 1.0f) ? 1 : (totalDx < -1.0f ? -1 : 0);
                rt.pillSpring.AnimateTo(std::tanh(totalDx / 44.0) * 6.0);
                DispatchChange();
                RequestRender();
            }
            return true;
        }

        if (draggingSlider_ >= 0 && draggingSlider_ < static_cast<int>(activeSliders_.size())) {
            ApplySliderValue(draggingSlider_, SliderValueFromX(draggingSlider_, ptDip.x));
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
        hoverIndex_ = -1;
        HideTooltip();
        RequestRender();
        return true;
    }

    if (msg == WM_CAPTURECHANGED) {
        pendingDrag_ = false;
        draggingSlider_ = -1;
        if (activeScrubStepper_ >= 0) {
            auto& rt = steppers_[activeScrubStepper_];
            rt.scrubbing = false;
            rt.didScrub = false;
            rt.pushDir = 0;
            rt.pillSpring.AnimateTo(0.0);
            activeScrubStepper_ = -1;
        }
        for (auto& rt : steppers_) {
            rt.spinHolding = false;
        }
        pressedId_ = ControlId::None;
        pressedIndex_ = -1;
        RequestRender();
        return true;
    }

    if (msg == WM_RBUTTONDOWN) {
        if (D2dUI::ContainsPt(cardRect_, ptDip)) {
            BlurAllSteppers(true);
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
        if (!zone) {
            BlurAllSteppers(true);
            return false;
        }
        if (zone->id != ControlId::StepperInput) {
            BlurAllSteppers(true);
        }

        if (zone->id == ControlId::SliderTrack) {
            draggingSlider_ = zone->index;
            focusedSlider_ = zone->index;
            ApplySliderValue(draggingSlider_, SliderValueFromX(draggingSlider_, ptDip.x));
            return true;
        }

        if (zone->id == ControlId::StepperPill && zone->index >= 0 && zone->index < static_cast<int>(activeSteppers_.size())) {
            activeScrubStepper_ = zone->index;
            auto& rt = steppers_[activeScrubStepper_];
            rt.dragStartX = ptDip.x;
            rt.lastDragX = ptDip.x;
            rt.accumValue = activeSteppers_[activeScrubStepper_].value;
            rt.didScrub = false;
            rt.scrubbing = false;
            rt.pushDir = 0;
            return true;
        }

        if (zone->id == ControlId::StepperInput) {
            BeginStepperEdit(zone->index);
            return true;
        }

        if ((zone->id == ControlId::StepperSpinUp || zone->id == ControlId::StepperSpinDown) &&
            zone->index >= 0 && zone->index < static_cast<int>(activeSteppers_.size())) {
            const int dir = (zone->id == ControlId::StepperSpinUp) ? 1 : -1;
            const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            auto& rt = steppers_[zone->index];
            rt.spinHolding = true;
            rt.spinDir = dir;
            rt.spinShift = shift;
            rt.spinCtrl = ctrl;
            rt.spinHoldStart = std::chrono::steady_clock::now();
            rt.spinLastRepeat = rt.spinHoldStart;
            pressedId_ = zone->id;
            pressedIndex_ = zone->index;
            StepStepperBy(zone->index, static_cast<float>(dir) * ActiveStepperStep(zone->index, shift, ctrl));
            return true;
        }

        if (zone->id == ControlId::CardDrag) {
            pendingDrag_ = true;
            dragDownPt_ = ptDip;
            return true;
        }

        pressedId_ = zone->id;
        pressedIndex_ = zone->index;
        RequestRender();
        return true;
    }

    if (msg == WM_LBUTTONUP) {
        pendingDrag_ = false;
        for (auto& rt : steppers_) {
            rt.spinHolding = false;
        }
        if (draggingSlider_ >= 0) {
            draggingSlider_ = -1;
            RequestRender();
            return true;
        }
        if (activeScrubStepper_ >= 0) {
            const int idx = activeScrubStepper_;
            auto& rt = steppers_[idx];
            const auto& sp = activeSteppers_[idx];
            if (!rt.didScrub && std::abs(ptDip.x - rt.dragStartX) < 3.0f) {
                WriteStepperField(sp.fieldIndex, sp.defaultValue);
                BuildTabDescriptors();
                rt.edit.text = FormatIntPx(sp.defaultValue);
                rt.pillSpring.v += 45.0;
                DispatchChange();
            }
            rt.scrubbing = false;
            rt.didScrub = false;
            rt.pushDir = 0;
            rt.pillSpring.AnimateTo(0.0);
            activeScrubStepper_ = -1;
            RequestRender();
            return true;
        }

        const ControlId clicked = pressedId_;
        const int clickedIndex = pressedIndex_;
        pressedId_ = ControlId::None;
        pressedIndex_ = -1;

        const HitZone* zone = HitTest(ptDip);
        if (zone && zone->id == clicked && zone->index == clickedIndex) {
            const auto& str = GetFooterStrings(state_.locale);
            switch (clicked) {
            case ControlId::EnableToggle:
                state_.data.enabled = !state_.data.enabled;
                toggleSpring_.AnimateTo(state_.data.enabled ? 1.0 : 0.0);
                if (!state_.data.enabled) {
                    BlurAllSteppers(false);
                }
                RebuildLayout();
                NotifyLayoutChanged();
                DispatchChange();
                break;
            case ControlId::CloseBtn:
            case ControlId::ContextCloseItem:
                CloseContextMenu();
                HideTooltip();
                BlurAllSteppers(true);
                if (callbacks_.onClose) callbacks_.onClose();
                break;
            case ControlId::TabBtn:
                if (clickedIndex >= 0 && clickedIndex < 3 && static_cast<int>(activeTab_) != clickedIndex) {
                    BlurAllSteppers(true);
                    activeTab_ = static_cast<FooterTab>(clickedIndex);
                    focusedSlider_ = -1;
                    for (auto& rt : steppers_) {
                        rt.pillSpring.SnapTo(0.0);
                    }
                    RebuildLayout();
                    NotifyLayoutChanged();
                }
                break;
            case ControlId::GroupResetBtn:
                ResetActiveGroup();
                break;
            case ControlId::SliderResetBtn:
                if (clickedIndex >= 0 && clickedIndex < static_cast<int>(activeSliders_.size())) {
                    ApplySliderValue(clickedIndex, activeSliders_[clickedIndex].defaultValue);
                }
                break;
            case ControlId::SaveBtn:
                if (callbacks_.onSave) callbacks_.onSave();
                state_.saved = state_.data;
                TriggerToast(str.saveStatusSuccess);
                break;
            case ControlId::ResetAllBtn: {
                BlurAllSteppers(false);
                constexpr Config::FooterData def{};
                state_.data = def;
                toggleSpring_.AnimateTo(state_.data.enabled ? 1.0 : 0.0);
                BuildTabDescriptors();
                RebuildLayout();
                NotifyLayoutChanged();
                if (callbacks_.onResetAll) callbacks_.onResetAll();
                TriggerToast(str.resetStatusSuccess);
                break;
            }
            default:
                break;
            }
        }
        RequestRender();
        return true;
    }

    if (msg == WM_MOUSEWHEEL) {
        if (!state_.data.enabled) return false;
        const HitZone* zone = HitTest(ptDip);
        if (!zone) return false;

        const short deltaZ = GET_WHEEL_DELTA_WPARAM(wParam);
        const float dir = (deltaZ > 0) ? 1.0f : -1.0f;
        const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;

        if (zone->id == ControlId::SliderTrack && zone->index >= 0 && zone->index < static_cast<int>(activeSliders_.size())) {
            const auto& sp = activeSliders_[zone->index];
            const float step = shift ? sp.largeStep : sp.step;
            ApplySliderValue(zone->index, sp.value + dir * step);
            return true;
        }
        if ((zone->id == ControlId::StepperPill || zone->id == ControlId::StepperInput ||
             zone->id == ControlId::StepperSpinUp || zone->id == ControlId::StepperSpinDown) &&
            zone->index >= 0 && zone->index < static_cast<int>(activeSteppers_.size())) {
            StepStepperBy(zone->index, dir * ActiveStepperStep(zone->index, shift, ctrl));
            return true;
        }
        return false;
    }

    if (msg == WM_KEYDOWN) {
        if (EditingStepperIndex() >= 0) {
            return HandleStepperKeyDown(wParam);
        }
        if (wParam == VK_ESCAPE) {
            if (contextMenu_.visible) {
                CloseContextMenu();
                return true;
            }
            HideTooltip();
            if (callbacks_.onClose) callbacks_.onClose();
            return true;
        }
        if (state_.data.enabled && focusedSlider_ >= 0 && focusedSlider_ < static_cast<int>(activeSliders_.size())) {
            float dir = 0.0f;
            if (wParam == VK_LEFT || wParam == VK_DOWN) dir = -1.0f;
            else if (wParam == VK_RIGHT || wParam == VK_UP) dir = 1.0f;
            if (dir != 0.0f) {
                const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
                const auto& sp = activeSliders_[focusedSlider_];
                const float step = shift ? sp.largeStep : sp.step;
                ApplySliderValue(focusedSlider_, sp.value + dir * step);
                return true;
            }
        }
        return false;
    }

    if (msg == WM_CHAR) {
        if (EditingStepperIndex() >= 0) {
            return HandleStepperChar(static_cast<wchar_t>(wParam));
        }
        return false;
    }

    (void)lParam;
    return false;
}

void FooterView::CollectHitRects(std::vector<D2D1_RECT_F>& outHitRects) const {
    outHitRects.clear();
    outHitRects.push_back(cardRect_);
    if (contextMenu_.visible) {
        outHitRects.push_back(contextMenu_.rect);
    }
}

void FooterView::OnWindowDeactivated() {
    hoverId_ = ControlId::None;
    hoverIndex_ = -1;
    pressedId_ = ControlId::None;
    pressedIndex_ = -1;
    draggingSlider_ = -1;
    pendingDrag_ = false;
    if (activeScrubStepper_ >= 0) {
        auto& rt = steppers_[activeScrubStepper_];
        rt.scrubbing = false;
        rt.didScrub = false;
        rt.pushDir = 0;
        rt.pillSpring.AnimateTo(0.0);
        activeScrubStepper_ = -1;
    }
    for (auto& rt : steppers_) {
        rt.spinHolding = false;
    }
    BlurAllSteppers(true);
    CloseContextMenu();
    HideTooltip();
    RequestRender();
}

void FooterView::RequestRender() const {
    if (requestRender_) requestRender_();
}

void FooterView::NotifyLayoutChanged() const {
    if (onLayoutChanged_) onLayoutChanged_();
}

} // namespace FooterUI
