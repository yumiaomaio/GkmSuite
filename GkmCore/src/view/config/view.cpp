/**
 * @file view.cpp
 * @brief Direct2D renderer and interaction controller replicating the config tool window.
 *
 * Key Mechanisms:
 * - Faithfully mirrors the 450px card shell: PromptDialog-style asymmetric header & body,
 *   scrollable 6-section settings list, overhanging bottom Save/Close capsules, pinned top-right
 *   5-action menu (Dark/Light, Zh/En, Refresh, Reset, About), and centered modal dialog.
 * - Direct2D Controls: Animated pill switches (ON/OFF), dropdown select popups with auto-flip,
 *   and Scheme-A elastic scrub/editable numeric boxes with DirectWrite wrapped descriptions.
 */

#include "view/config/view.hpp"
#include "view/common/svg_path.hpp"

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <numbers>

namespace ConfigUI {
namespace {

constexpr float kCardLeft = 18.0f;
constexpr float kCardTop = 14.0f;
constexpr float kCardWidth = 450.0f;
constexpr float kHeaderHeight = 38.0f;
constexpr float kHeaderBodyGap = 7.0f;
constexpr float kBodyHeight = 614.0f;
constexpr float kBodyCornerTop = 3.5f;
constexpr float kBodyCornerBottomRight = 3.5f;
constexpr float kBodyCornerBottomLeft = 28.0f;
constexpr float kHeaderCornerTopLeft = 3.0f;
constexpr float kHeaderCornerTopRight = 19.0f;
constexpr float kHeaderCornerBottom = 2.5f;
constexpr float kNotchRadius = 8.5f;
constexpr float kBtnWidth = 164.0f;
constexpr float kBtnHeight = 42.0f;
constexpr float kBtnGap = 24.0f;
constexpr float kBtnOverhang = kBtnHeight * 0.5f;
constexpr float kSlotGap = 3.5f;
constexpr float kSlotPillH = kBtnOverhang + kSlotGap;
constexpr float kBodyPadX = 22.0f;
constexpr float kScrollWheelStep = 48.0f;

constexpr char kStarPathD[] = "M 12,2 L 14.3,9.7 L 22,12 L 14.3,14.3 L 12,22 L 9.7,14.3 L 2,12 L 9.7,9.7 Z";
constexpr char kChevronD[] = "M 0,0 L 5,5 L 10,0";
constexpr char kCheckD[] = "M 1,4.8 L 4.5,8.3 L 11,1.5";

void AddStarFigure(ID2D1GeometrySink* sink, D2D1_POINT_2F center, float outerR, float innerR) {
    constexpr int kPoints = 8;
    sink->BeginFigure(D2D1::Point2F(center.x, center.y - outerR), D2D1_FIGURE_BEGIN_FILLED);
    for (int i = 1; i < kPoints; ++i) {
        const float angle = (static_cast<float>(i) * 45.0f - 90.0f) * std::numbers::pi_v<float> / 180.0f;
        const float r = (i % 2 == 0) ? outerR : innerR;
        sink->AddLine(D2D1::Point2F(
            center.x + r * std::cos(angle),
            center.y + r * std::sin(angle)));
    }
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
}

void DrawPillShadowAndText(
    ID2D1DeviceContext* dc,
    ID2D1SolidColorBrush* br,
    const D2D1_RECT_F& rect,
    float pillRad)
{
    static constexpr float kPillShadowAlphas[3] = {0.11f, 0.07f, 0.03f};
    for (int sIdx = 0; sIdx < 3; ++sIdx) {
        const float dy = 1.0f + 1.5f * static_cast<float>(sIdx);
        br->SetColor(D2dUI::HexColor(0x676767, kPillShadowAlphas[sIdx]));
        dc->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(rect.left + 1.5f, rect.top + dy, rect.right - 1.5f, rect.bottom + dy), pillRad, pillRad),
            br);
    }
}

} // namespace

ConfigView::ConfigView(ID2D1Factory1* d2d, IDWriteFactory* dwrite)
    : d2d_(d2d), dwrite_(dwrite)
{
    cursorArrow_ = LoadCursorW(nullptr, IDC_ARROW);
    cursorSizeWe_ = LoadCursorW(nullptr, IDC_SIZEWE);
    cursorIBeam_ = LoadCursorW(nullptr, IDC_IBEAM);

    headerRect_ = D2D1::RectF(kCardLeft, kCardTop, kCardLeft + kCardWidth, kCardTop + kHeaderHeight);
    bodyCardRect_ = D2D1::RectF(kCardLeft, headerRect_.bottom + kHeaderBodyGap, kCardLeft + kCardWidth, headerRect_.bottom + kHeaderBodyGap + kBodyHeight);
    cardRect_ = D2D1::RectF(kCardLeft, kCardTop, kCardLeft + kCardWidth, bodyCardRect_.bottom);

    const float headerMidY = (headerRect_.top + headerRect_.bottom) * 0.5f;
    headerTitleRect_ = D2D1::RectF(headerRect_.left + 24.0f, headerRect_.top, headerRect_.right - 64.0f, headerRect_.bottom);
    sparkRCenter_ = D2D1::Point2F(headerRect_.right - 28.0f, headerMidY);

    scrollViewportRect_ = D2D1::RectF(
        bodyCardRect_.left,
        bodyCardRect_.top,
        bodyCardRect_.right,
        bodyCardRect_.bottom - (kSlotPillH + 6.0f));

    bottomAreaRect_ = D2D1::RectF(
        bodyCardRect_.left,
        bodyCardRect_.bottom - kSlotPillH,
        bodyCardRect_.right,
        bodyCardRect_.bottom);

    constexpr float menuBtnSize = 30.0f;
    menuFabRect_ = D2D1::RectF(
        bodyCardRect_.right - 16.0f - menuBtnSize,
        bodyCardRect_.top + 12.0f,
        bodyCardRect_.right - 16.0f,
        bodyCardRect_.top + 12.0f + menuBtnSize);

    const float btnY = bodyCardRect_.bottom - kBtnOverhang;
    constexpr float totalBtnsW = kBtnWidth * 2.0f + kBtnGap;
    const float btnsStartX = bodyCardRect_.left + (kCardWidth - totalBtnsW) * 0.5f;
    saveBtnRect_ = D2D1::RectF(btnsStartX, btnY, btnsStartX + kBtnWidth, btnY + kBtnHeight);
    closeBtnRect_ = D2D1::RectF(saveBtnRect_.right + kBtnGap, btnY, saveBtnRect_.right + kBtnGap + kBtnWidth, btnY + kBtnHeight);

    EnsureResources();
    items_ = BuildDefaultSchema();
    runtimes_.resize(items_.size());
    for (size_t i = 0; i < items_.size(); ++i) {
        runtimes_[i].boolSpring.stiffness = 420.0;
        runtimes_[i].boolSpring.damping = 28.0;
        runtimes_[i].boolSpring.SnapTo(items_[i].boolVal ? 1.0 : 0.0);
        runtimes_[i].gripSpring.stiffness = 380.0;
        runtimes_[i].gripSpring.damping = 22.0;
        runtimes_[i].gripSpring.SnapTo(0.0);
        runtimes_[i].edit.text = FormatNumberItem(items_[i]);
    }

    lastTickTime_ = std::chrono::steady_clock::now();
    RebuildContentMetrics();
    RebuildHitZones();
}

void ConfigView::EnsureResources() {
    if (!d2d_ || !dwrite_) return;
    if (!fmtHeader15_5Bold_) {
        const wchar_t* uiFont = L"Microsoft YaHei UI";
        const wchar_t* segoe = L"Segoe UI";
        fmtHeader15_5Bold_ = D2dUI::MakeFont(dwrite_, uiFont, 15.5f, DWRITE_FONT_WEIGHT_BOLD);
        fmtSection14_5Bold_ = D2dUI::MakeFont(dwrite_, uiFont, 14.5f, DWRITE_FONT_WEIGHT_BOLD);
        fmtRowTitle13_5Bold_ = D2dUI::MakeFont(dwrite_, uiFont, 13.5f, DWRITE_FONT_WEIGHT_BOLD);
        fmtDesc11_5_ = D2dUI::MakeFont(dwrite_, uiFont, 11.5f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        if (fmtDesc11_5_) {
            fmtDesc11_5_->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        }
        fmtControl12_5Semi_ = D2dUI::MakeFont(dwrite_, uiFont, 12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        fmtSelect12_5Semi_ = D2dUI::MakeFont(dwrite_, uiFont, 12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        if (fmtSelect12_5Semi_) {
            ComPtr<IDWriteInlineObject> ellipsis;
            if (SUCCEEDED(dwrite_->CreateEllipsisTrimmingSign(fmtSelect12_5Semi_.Get(), &ellipsis))) {
                DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
                fmtSelect12_5Semi_->SetTrimming(&trimming, ellipsis.Get());
            }
        }
        fmtSwitchTag9Bold_ = D2dUI::MakeFont(dwrite_, segoe, 9.0f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtSave15Bold_ = D2dUI::MakeFont(dwrite_, uiFont, 15.0f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtMenu13Bold_ = D2dUI::MakeFont(dwrite_, uiFont, 13.0f, DWRITE_FONT_WEIGHT_BOLD);
        fmtBadge10Bold_ = D2dUI::MakeFont(dwrite_, uiFont, 10.5f, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtModalTitle15Bold_ = D2dUI::MakeFont(dwrite_, uiFont, 15.0f, DWRITE_FONT_WEIGHT_BOLD);
        fmtModalBody13_ = D2dUI::MakeFont(dwrite_, uiFont, 13.0f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        if (fmtModalBody13_) {
            fmtModalBody13_->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        }
        fmtToast12Semi_ = D2dUI::MakeFont(dwrite_, uiFont, 12.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    if (!geoStar_) {
        geoStar_ = D2dUI::CreateGeometryFromSvgPath(d2d_, kStarPathD);
        geoChevron_ = D2dUI::CreateGeometryFromSvgPath(d2d_, kChevronD);
        geoCheck_ = D2dUI::CreateGeometryFromSvgPath(d2d_, kCheckD);
        roundStroke_ = D2dUI::MakeRoundStrokeStyle(d2d_);

        const float headerMidY = (headerRect_.top + headerRect_.bottom) * 0.5f;

        // PromptDialog-style asymmetric header: sharp left/bottom-right micro-corners, large top-right arc + left notch
        d2d_->CreatePathGeometry(&geoHeader_);
        if (geoHeader_) {
            ComPtr<ID2D1GeometrySink> sink;
            if (SUCCEEDED(geoHeader_->Open(&sink))) {
                sink->SetFillMode(D2D1_FILL_MODE_ALTERNATE);
                D2dUI::AddRoundedRectFigure(
                    sink.Get(), headerRect_,
                    kHeaderCornerTopLeft, kHeaderCornerTopRight,
                    kHeaderCornerBottom, kHeaderCornerBottom);
                const float cx = headerRect_.left;
                sink->BeginFigure(D2D1::Point2F(cx + kNotchRadius, headerMidY), D2D1_FIGURE_BEGIN_FILLED);
                sink->AddArc(D2D1::ArcSegment(
                    D2D1::Point2F(cx - kNotchRadius, headerMidY),
                    D2D1::SizeF(kNotchRadius, kNotchRadius),
                    0.0f, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
                sink->AddArc(D2D1::ArcSegment(
                    D2D1::Point2F(cx + kNotchRadius, headerMidY),
                    D2D1::SizeF(kNotchRadius, kNotchRadius),
                    0.0f, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
                sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                sink->Close();
            }
        }

        // PromptDialog-style asymmetric body: small top & bottom-right corners, prominent bottom-left corner,
        // plus two overhanging-button cutout slots along the bottom edge (D2D1_FILL_MODE_ALTERNATE).
        d2d_->CreatePathGeometry(&geoBody_);
        if (geoBody_) {
            ComPtr<ID2D1GeometrySink> sink;
            if (SUCCEEDED(geoBody_->Open(&sink))) {
                sink->SetFillMode(D2D1_FILL_MODE_ALTERNATE);
                D2dUI::AddRoundedRectFigure(
                    sink.Get(), bodyCardRect_,
                    kBodyCornerTop, kBodyCornerTop,
                    kBodyCornerBottomRight, kBodyCornerBottomLeft);

                constexpr float straightW = std::max(0.0f, kBtnWidth - kBtnHeight);
                const float halfW = straightW * 0.5f + kSlotPillH;
                const float slotTop = bodyCardRect_.bottom - kSlotPillH;
                auto addSlot = [&](D2D1_RECT_F btnR) {
                    const float cx = (btnR.left + btnR.right) * 0.5f;
                    const D2D1_RECT_F sr{cx - halfW, slotTop, cx + halfW, slotTop + 2.0f * kSlotPillH};
                    D2dUI::AddRoundedRectFigure(sink.Get(), sr, kSlotPillH, kSlotPillH, kSlotPillH, kSlotPillH);
                };
                addSlot(saveBtnRect_);
                addSlot(closeBtnRect_);
                sink->Close();
            }
        }

        // Right 27% slanted shine quad: polygon(38% 0, 100% 0, 100% 100%, 0 100%)
        d2d_->CreatePathGeometry(&geoShine_);
        if (geoShine_) {
            ComPtr<ID2D1GeometrySink> sink;
            if (SUCCEEDED(geoShine_->Open(&sink))) {
                const float w = (headerRect_.right - headerRect_.left) * 0.27f;
                const float x0 = headerRect_.right - w;
                sink->BeginFigure(D2D1::Point2F(x0 + 0.38f * w, headerRect_.top), D2D1_FIGURE_BEGIN_FILLED);
                sink->AddLine(D2D1::Point2F(headerRect_.right, headerRect_.top));
                sink->AddLine(D2D1::Point2F(headerRect_.right, headerRect_.bottom));
                sink->AddLine(D2D1::Point2F(x0, headerRect_.bottom));
                sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                sink->Close();
            }
        }

        // Left 8-point star peeking behind the notch + right 8-point star
        d2d_->CreatePathGeometry(&geoSparkL_);
        if (geoSparkL_) {
            ComPtr<ID2D1GeometrySink> sink;
            if (SUCCEEDED(geoSparkL_->Open(&sink))) {
                AddStarFigure(sink.Get(), D2D1::Point2F(headerRect_.left + 1.0f, headerMidY), 6.2f, 1.9f);
                sink->Close();
            }
        }
        d2d_->CreatePathGeometry(&geoSparkR_);
        if (geoSparkR_) {
            ComPtr<ID2D1GeometrySink> sink;
            if (SUCCEEDED(geoSparkR_->Open(&sink))) {
                AddStarFigure(sink.Get(), sparkRCenter_, 6.8f, 2.35f);
                sink->Close();
            }
        }
    }
}

std::wstring ConfigView::FormatNumberItem(const SettingDefinition& item) const {
    if (item.type == SettingType::Integer) {
        wchar_t buf[32]{};
        std::swprintf(buf, 32, L"%d", item.intVal);
        return buf;
    }
    wchar_t buf[32]{};
    const int dp = (item.step <= 0.25f) ? 2 : 1;
    std::swprintf(buf, 32, dp == 2 ? L"%.2f" : L"%.1f", item.floatVal);
    return buf;
}

void ConfigView::SetItems(const std::vector<SettingDefinition>& items) {
    BlurAllNumberEdits(false);
    CloseDropdown();
    CloseSectionMenu();
    SetMenuOpen(false);
    modal_.visible = false;
    scrollAnimActive_ = false;
    flashSectionIdx_ = -1;
    sectionHintActive_ = false;
    items_ = items;
    runtimes_.resize(items_.size());
    for (size_t i = 0; i < items_.size(); ++i) {
        auto& rt = runtimes_[i];
        rt.boolSpring.stiffness = 420.0;
        rt.boolSpring.damping = 28.0;
        rt.boolSpring.SnapTo(items_[i].boolVal ? 1.0 : 0.0);
        rt.gripSpring.stiffness = 380.0;
        rt.gripSpring.damping = 22.0;
        rt.gripSpring.SnapTo(0.0);
        rt.edit.Blur(FormatNumberItem(items_[i]));
    }
    metricsDirty_ = true;
    RebuildContentMetrics();
    RebuildHitZones();
    NotifyLayoutChanged();
    RequestRender();
}

void ConfigView::SetLocale(Locale locale) {
    if (locale_ == locale) return;
    locale_ = locale;
    CloseSectionMenu();
    metricsDirty_ = true;
    RebuildContentMetrics();
    RebuildHitZones();
    NotifyLayoutChanged();
    RequestRender();
}

void ConfigView::SetLightMode(bool lightMode) {
    if (lightMode_ == lightMode) return;
    lightMode_ = lightMode;
    RequestRender();
}

void ConfigView::TriggerToast(const std::wstring& message) {
    toast_.Trigger(message);
    RequestRender();
}

void ConfigView::TriggerSectionHint() {
    sectionHintActive_ = true;
    sectionHintStart_ = std::chrono::steady_clock::now();
    RequestRender();
}

void ConfigView::RebuildContentMetrics() {
    EnsureResources();
    metricsDirty_ = false;
    itemLayouts_.clear();
    itemLayouts_.resize(items_.size());
    sectionCounts_.fill(0);
    sectionScrollYs_.fill(0.0f);

    const auto& str = GetConfigStrings(locale_);
    const float innerL = cardRect_.left + kBodyPadX;
    const float innerR = cardRect_.right - kBodyPadX;
    const float descWidth = std::max(100.0f, innerR - innerL);

    float y = 18.0f;
    for (size_t i = 0; i < items_.size(); ++i) {
        const auto& item = items_[i];
        auto& lay = itemLayouts_[i];
        lay.itemIndex = static_cast<int>(i);
        lay.section = item.section;
        const size_t secIdx = static_cast<size_t>(item.section);
        if (secIdx < kSectionCount) {
            ++sectionCounts_[secIdx];
        }
        lay.startsSection = (i == 0 || items_[i - 1].section != item.section);

        if (lay.startsSection) {
            float headerY = y;
            if (i > 0) {
                y += 10.0f; // space before divider
                lay.sectionTopY = y;
                y += 4.0f + 16.0f; // thick-divider + gap
                headerY = y;
            } else {
                lay.sectionTopY = y;
            }
            if (secIdx < kSectionCount) {
                sectionScrollYs_[secIdx] = std::max(0.0f, headerY - 18.0f);
                const std::wstring& secTitle = str.sectionTitles[secIdx];
                const float titleW = D2dUI::MeasureWidth(dwrite_, fmtSection14_5Bold_.Get(), secTitle);
                const float badgeW = (item.section == SettingSection::Experimental)
                    ? (D2dUI::MeasureWidth(dwrite_, fmtBadge10Bold_.Get(), str.expBadge) + 20.0f)
                    : 0.0f;
                const float maxRight = (i == 0) ? (innerR - 40.0f) : innerR;
                const float pillRight = std::min(maxRight, innerL + 14.0f + titleW + badgeW + 28.0f);
                lay.sectionHeaderRect = D2D1::RectF(innerL - 6.0f, headerY - 2.0f, pillRight, headerY + 24.0f);
            }
            y += 22.0f + 14.0f; // section title + bottom gap
        }

        lay.rowTopY = y;
        const float ctrlH = (item.type == SettingType::Boolean) ? 28.0f : 32.0f;
        const float rowH = std::max(ctrlH, 28.0f);
        const float ctrlY = y + (rowH - ctrlH) * 0.5f;

        if (item.type == SettingType::Boolean) {
            lay.controlRect = D2D1::RectF(innerR - 52.0f, ctrlY, innerR, ctrlY + 28.0f);
        } else if (item.type == SettingType::Select) {
            lay.controlRect = D2D1::RectF(innerR - 170.0f, ctrlY, innerR, ctrlY + 32.0f);
        } else {
            constexpr float boxW = 104.0f;
            lay.controlRect = D2D1::RectF(innerR - boxW, ctrlY, innerR, ctrlY + 32.0f);
            lay.gripRect = D2D1::RectF(lay.controlRect.left + 3.0f, ctrlY + 3.0f, lay.controlRect.left + 25.0f, ctrlY + 29.0f);
            lay.numInputRect = D2D1::RectF(lay.gripRect.right + 2.0f, ctrlY + 1.0f, lay.controlRect.right - 2.0f, ctrlY + 31.0f);
        }

        lay.titleBottomY = y + rowH;
        lay.descTopY = lay.titleBottomY + 6.0f;

        float descH = 16.0f;
        const std::wstring& desc = item.Desc(locale_);
        if (dwrite_ && fmtDesc11_5_ && !desc.empty()) {
            if (SUCCEEDED(dwrite_->CreateTextLayout(
                    desc.c_str(), static_cast<UINT32>(desc.size()), fmtDesc11_5_.Get(),
                    descWidth, 400.0f, &lay.descLayout))) {
                DWRITE_TEXT_METRICS tm{};
                lay.descLayout->GetMetrics(&tm);
                descH = std::max(14.0f, std::ceil(tm.height));
            }
        }

        lay.rowBottomY = lay.descTopY + descH;
        y = lay.rowBottomY + 16.0f;
    }

    contentHeight_ = y + 18.0f;
    const float vpH = scrollViewportRect_.bottom - scrollViewportRect_.top;
    const float maxScroll = std::max(0.0f, contentHeight_ - vpH);
    scrollY_ = std::clamp(scrollY_, 0.0f, maxScroll);
}

void ConfigView::RebuildHitZones() {
    hitZones_.clear();

    const float vpH = scrollViewportRect_.bottom - scrollViewportRect_.top;
    const float maxScroll = std::max(0.0f, contentHeight_ - vpH);
    if (maxScroll > 1.0f) {
        const float trackTop = scrollViewportRect_.top + 6.0f;
        const float trackBot = scrollViewportRect_.bottom - 6.0f;
        const float trackH = std::max(20.0f, trackBot - trackTop);
        const float thumbH = std::max(28.0f, trackH * (vpH / contentHeight_));
        const float ratio = scrollY_ / maxScroll;
        const float thumbTop = trackTop + ratio * (trackH - thumbH);
        scrollThumbRect_ = D2D1::RectF(cardRect_.right - 7.0f, thumbTop, cardRect_.right - 2.0f, thumbTop + thumbH);
    } else {
        scrollThumbRect_ = {};
    }

    // 1. Top modal takes priority when open
    if (modal_.visible) {
        constexpr float modalW = 326.0f;
        constexpr float modalH = 168.0f;
        const float mx = bodyCardRect_.left + (kCardWidth - modalW) * 0.5f;
        const float my = bodyCardRect_.top + (kBodyHeight - modalH) * 0.5f;
        modal_.boxRect = D2D1::RectF(mx, my, mx + modalW, my + modalH);
        modal_.closeBtnRect = D2D1::RectF(mx + 22.0f, my + modalH - 52.0f, mx + modalW - 22.0f, my + modalH - 16.0f);
        hitZones_.push_back({ControlId::ModalCloseBtn, modal_.closeBtnRect, -1, -1});
        hitZones_.push_back({ControlId::ModalBackdrop, headerRect_, -1, -1});
        hitZones_.push_back({ControlId::ModalBackdrop, bodyCardRect_, -1, -1});
        hitZones_.push_back({ControlId::ModalBackdrop, saveBtnRect_, -1, -1});
        hitZones_.push_back({ControlId::ModalBackdrop, closeBtnRect_, -1, -1});
        return;
    }

    // 2. Floating menu anchored below the pinned top-right menu button
    if (menuOpen_) {
        constexpr float menuW = 168.0f;
        constexpr float itemH = 38.0f;
        const float menuH = 12.0f + 5.0f * itemH;
        const float mx = menuFabRect_.right - menuW;
        const float my = menuFabRect_.bottom + 8.0f;
        menuRect_ = D2D1::RectF(mx, my, mx + menuW, my + menuH);
        for (int i = 0; i < 5; ++i) {
            const float iy = my + 6.0f + static_cast<float>(i) * itemH;
            menuItemRects_[i] = D2D1::RectF(mx + 6.0f, iy, mx + menuW - 6.0f, iy + itemH);
            hitZones_.push_back({ControlId::MenuItem, menuItemRects_[i], i, -1});
        }
    }

    // 3. Open select dropdown
    if (openDropdownIdx_ >= 0 && openDropdownIdx_ < static_cast<int>(items_.size())) {
        const auto& item = items_[openDropdownIdx_];
        const auto& lay = itemLayouts_[openDropdownIdx_];
        const D2D1_RECT_F trigScreen{
            lay.controlRect.left,
            scrollViewportRect_.top + lay.controlRect.top - scrollY_,
            lay.controlRect.right,
            scrollViewportRect_.top + lay.controlRect.bottom - scrollY_,
        };
        constexpr float optH = 32.0f;
        const float dropH = 10.0f + static_cast<float>(item.options.size()) * optH;
        const float dropW = std::max(182.0f, trigScreen.right - trigScreen.left);
        const float dropL = trigScreen.right - dropW;
        float dropT = trigScreen.bottom + 4.0f;
        if (dropT + dropH > bottomAreaRect_.top - 4.0f) {
            dropT = std::max(headerRect_.bottom + 4.0f, trigScreen.top - 4.0f - dropH);
        }
        dropdownRect_ = D2D1::RectF(dropL, dropT, dropL + dropW, dropT + dropH);
        dropdownOptionRects_.resize(item.options.size());
        for (size_t k = 0; k < item.options.size(); ++k) {
            const float oy = dropT + 5.0f + static_cast<float>(k) * optH;
            dropdownOptionRects_[k] = D2D1::RectF(dropL + 5.0f, oy, dropL + dropW - 5.0f, oy + optH);
            hitZones_.push_back({ControlId::SelectOptionItem, dropdownOptionRects_[k], openDropdownIdx_, static_cast<int>(k)});
        }
    } else {
        dropdownOptionRects_.clear();
    }

    // 3b. Open section hamburger navigation menu
    if (openSectionIdx_ >= 0 && openSectionIdx_ < static_cast<int>(kSectionCount)) {
        const ItemLayout* secLay = nullptr;
        for (const auto& lay : itemLayouts_) {
            if (lay.startsSection && static_cast<int>(lay.section) == openSectionIdx_) {
                secLay = &lay;
                break;
            }
        }
        if (secLay) {
            const D2D1_RECT_F trigScreen{
                secLay->sectionHeaderRect.left,
                scrollViewportRect_.top + secLay->sectionHeaderRect.top - scrollY_,
                secLay->sectionHeaderRect.right,
                scrollViewportRect_.top + secLay->sectionHeaderRect.bottom - scrollY_,
            };
            constexpr float menuW = 236.0f;
            constexpr float itemH = 34.0f;
            const float menuH = 12.0f + static_cast<float>(kSectionCount) * itemH;
            const float menuL = std::max(bodyCardRect_.left + 16.0f, trigScreen.left);
            float menuT = trigScreen.bottom + 6.0f;
            if (menuT + menuH > bottomAreaRect_.top - 6.0f) {
                menuT = std::max(scrollViewportRect_.top + 6.0f, trigScreen.top - 6.0f - menuH);
            }
            sectionMenuRect_ = D2D1::RectF(menuL, menuT, menuL + menuW, menuT + menuH);
            for (size_t k = 0; k < kSectionCount; ++k) {
                const float iy = menuT + 6.0f + static_cast<float>(k) * itemH;
                sectionMenuItemRects_[k] = D2D1::RectF(menuL + 6.0f, iy, menuL + menuW - 6.0f, iy + itemH);
                hitZones_.push_back({ControlId::SectionMenuItem, sectionMenuItemRects_[k], static_cast<int>(k), -1});
            }
        }
    }

    // 4. Fixed Header, Top-Right Menu & Bottom Action Buttons (prioritized above scrolled content)
    hitZones_.push_back({ControlId::HeaderDrag, headerRect_, -1, -1});
    hitZones_.push_back({ControlId::MenuFab, menuFabRect_, -1, -1});
    hitZones_.push_back({ControlId::CloseBtn, closeBtnRect_, -1, -1});
    hitZones_.push_back({ControlId::SaveBtn, saveBtnRect_, -1, -1});

    if (maxScroll > 1.0f) {
        const D2D1_RECT_F thumbHit = D2D1::RectF(scrollThumbRect_.left - 6.0f, scrollThumbRect_.top, scrollThumbRect_.right + 2.0f, scrollThumbRect_.bottom);
        hitZones_.push_back({ControlId::ScrollThumb, thumbHit, -1, -1});
    }

    // 5. Scrollable row controls clipped to viewport
    auto toViewport = [&](D2D1_RECT_F r) {
        return D2D1::RectF(
            r.left,
            scrollViewportRect_.top + r.top - scrollY_,
            r.right,
            scrollViewportRect_.top + r.bottom - scrollY_);
    };

    for (size_t i = 0; i < items_.size(); ++i) {
        const auto& item = items_[i];
        const auto& lay = itemLayouts_[i];
        if (lay.startsSection) {
            const D2D1_RECT_F hr = toViewport(lay.sectionHeaderRect);
            if (hr.bottom > scrollViewportRect_.top && hr.top < scrollViewportRect_.bottom) {
                const D2D1_RECT_F clampedHdr{
                    hr.left,
                    std::max(hr.top, scrollViewportRect_.top),
                    hr.right,
                    std::min(hr.bottom, scrollViewportRect_.bottom),
                };
                if (clampedHdr.bottom > clampedHdr.top) {
                    hitZones_.push_back({ControlId::SectionHeader, clampedHdr, static_cast<int>(lay.section), -1});
                }
            }
        }

        const D2D1_RECT_F vr = toViewport(lay.controlRect);
        if (vr.bottom <= scrollViewportRect_.top || vr.top >= scrollViewportRect_.bottom) continue;

        const D2D1_RECT_F clamped{
            vr.left,
            std::max(vr.top, scrollViewportRect_.top),
            vr.right,
            std::min(vr.bottom, scrollViewportRect_.bottom),
        };
        if (clamped.bottom <= clamped.top) continue;

        const int idx = static_cast<int>(i);
        if (item.type == SettingType::Boolean) {
            hitZones_.push_back({ControlId::BoolSwitch, clamped, idx, -1});
        } else if (item.type == SettingType::Select) {
            hitZones_.push_back({ControlId::SelectTrigger, clamped, idx, -1});
        } else {
            const D2D1_RECT_F gr = toViewport(itemLayouts_[i].gripRect);
            const D2D1_RECT_F ir = toViewport(itemLayouts_[i].numInputRect);
            hitZones_.push_back({ControlId::NumGrip, {gr.left, std::max(gr.top, scrollViewportRect_.top), gr.right, std::min(gr.bottom, scrollViewportRect_.bottom)}, idx, -1});
            hitZones_.push_back({ControlId::NumInput, {ir.left, std::max(ir.top, scrollViewportRect_.top), ir.right, std::min(ir.bottom, scrollViewportRect_.bottom)}, idx, -1});
        }
    }
}

void ConfigView::EnsureRenderTargetResources(ID2D1DeviceContext* dc, bool lightMode) {
    if (!dc) return;
    if (cachedDc_ != dc) {
        cachedDc_ = dc;
        hasCachedFade_ = false;
        headerLayer_.Reset();
        bodyLayer_.Reset();
        headerGrad_.Reset();
        scrollFadeGrad_.Reset();
        dc->CreateLayer(&headerLayer_);
        dc->CreateLayer(&bodyLayer_);

        static const D2D1_GRADIENT_STOP kHeaderStops[] = {
            {0.00f, D2dUI::HexColor(0xF7951D)},
            {0.75f, D2dUI::HexColor(0xF9A834)},
            {1.00f, D2dUI::HexColor(0xF9AE3C)},
        };
        headerGrad_ = D2dUI::MakeLinearGradient(
            dc,
            D2D1::Point2F(headerRect_.left, headerRect_.top),
            D2D1::Point2F(headerRect_.right, headerRect_.top),
            kHeaderStops, 3);
    }

    if (!hasCachedFade_ || cachedFadeLightMode_ != lightMode) {
        cachedFadeLightMode_ = lightMode;
        hasCachedFade_ = true;
        const auto pal = GetConfigPalette(lightMode);
        const D2D1_GRADIENT_STOP bgStops[] = {
            {0.00f, D2D1::ColorF(pal.bgModal.r, pal.bgModal.g, pal.bgModal.b, 0.0f)},
            {1.00f, pal.bgModal},
        };
        scrollFadeGrad_ = D2dUI::MakeLinearGradient(
            dc,
            D2D1::Point2F(0.0f, scrollViewportRect_.bottom - 14.0f),
            D2D1::Point2F(0.0f, scrollViewportRect_.bottom),
            bgStops, 2);
    }
}

bool ConfigView::Render(ID2D1DeviceContext* dc, D2D1_SIZE_F) {
    EnsureResources();
    EnsureRenderTargetResources(dc, lightMode_);
    if (metricsDirty_) {
        RebuildContentMetrics();
        RebuildHitZones();
    }

    const auto now = std::chrono::steady_clock::now();
    if (!tickInitialized_) {
        tickInitialized_ = true;
        lastTickTime_ = now;
    }
    const double dt = std::clamp(std::chrono::duration<double>(now - lastTickTime_).count(), 0.001, 0.05);
    lastTickTime_ = now;

    bool anyAnim = false;
    if (scrollAnimActive_) {
        const float u = D2dUI::ElapsedMs(scrollAnimStart_, now) / 240.0f;
        if (u >= 1.0f) {
            ApplyScrollY(scrollAnimToY_);
            scrollAnimActive_ = false;
        } else {
            const float eased = D2dUI::EaseOutCubic(u);
            ApplyScrollY(scrollAnimFromY_ + (scrollAnimToY_ - scrollAnimFromY_) * eased);
            anyAnim = true;
        }
    }

    float activeFlashAlpha = 0.0f;
    if (flashSectionIdx_ >= 0) {
        const float u = D2dUI::ElapsedMs(flashSectionStart_, now) / 650.0f;
        if (u >= 1.0f) {
            flashSectionIdx_ = -1;
        } else {
            activeFlashAlpha = 1.0f - D2dUI::EaseOutCubic(u);
            anyAnim = true;
        }
    }

    float sectionHintAlpha = 0.0f;
    if (sectionHintActive_) {
        constexpr float kHintDelayMs = 180.0f;
        constexpr float kPulse1Ms = 750.0f;
        constexpr float kPulse2Ms = 1000.0f;
        constexpr float kHintDurationMs = kPulse1Ms + kPulse2Ms;
        const float elapsed = D2dUI::ElapsedMs(sectionHintStart_, now);
        if (elapsed >= kHintDelayMs + kHintDurationMs) {
            sectionHintActive_ = false;
        } else {
            if (elapsed > kHintDelayMs) {
                const float t = elapsed - kHintDelayMs;
                if (t < kPulse1Ms) {
                    constexpr float kRise1Ms = 240.0f;
                    if (t < kRise1Ms) {
                        sectionHintAlpha = std::sin((t / kRise1Ms) * (std::numbers::pi_v<float> * 0.5f));
                    } else {
                        const float d = (t - kRise1Ms) / (kPulse1Ms - kRise1Ms);
                        const float c = 0.5f * (1.0f + std::cos(d * std::numbers::pi_v<float>));
                        sectionHintAlpha = 0.18f + 0.82f * c;
                    }
                } else {
                    const float t2 = t - kPulse1Ms;
                    constexpr float kRise2Ms = 260.0f;
                    if (t2 < kRise2Ms) {
                        const float r = std::sin((t2 / kRise2Ms) * (std::numbers::pi_v<float> * 0.5f));
                        sectionHintAlpha = 0.18f + 0.82f * r;
                    } else {
                        const float d = (t2 - kRise2Ms) / (kPulse2Ms - kRise2Ms);
                        sectionHintAlpha = 1.0f - D2dUI::EaseOutCubic(d);
                    }
                }
            }
            anyAnim = true;
        }
    }

    for (auto& rt : runtimes_) {
        rt.boolSpring.Step(dt);
        rt.gripSpring.Step(dt);
        if (std::abs(rt.boolSpring.x - rt.boolSpring.target) > 0.001 || std::abs(rt.boolSpring.v) > 0.02 ||
            std::abs(rt.gripSpring.x - rt.gripSpring.target) > 0.02 || std::abs(rt.gripSpring.v) > 0.08 ||
            rt.edit.focused) {
            anyAnim = true;
        }
    }

    const auto pal = GetConfigPalette(lightMode_);
    const auto& str = GetConfigStrings(locale_);
    auto* br = brushCache_.Get(dc, pal.bgModal);
    if (!br) return false;

    // 1. PromptDialog-style Floating Header Bar (peeking notch star + asymmetric pill + slanted shine + right sparkles)
    {
        if (geoHeader_) {
            D2D1_MATRIX_3X2_F prev{};
            dc->GetTransform(&prev);
            dc->SetTransform(D2D1::Matrix3x2F::Translation(0.0f, 2.0f) * prev);
            dc->PushAxisAlignedClip(headerRect_, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            br->SetColor(D2dUI::HexColor(0x676767, 0.14f));
            dc->FillGeometry(geoHeader_.Get(), br);
            dc->PopAxisAlignedClip();
            dc->SetTransform(prev);
        }

        if (geoSparkL_) {
            br->SetColor(D2dUI::HexColor(0xF7941D));
            dc->FillGeometry(geoSparkL_.Get(), br);
        }

        if (geoHeader_) {
            dc->PushAxisAlignedClip(headerRect_, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            if (headerGrad_) {
                dc->FillGeometry(geoHeader_.Get(), headerGrad_.Get());
            }
            dc->PopAxisAlignedClip();

            if (geoShine_ && headerLayer_) {
                dc->PushLayer(D2D1::LayerParameters(headerRect_, geoHeader_.Get()), headerLayer_.Get());
                br->SetColor(D2dUI::HexColor(0xFFFFFF, 0.42f));
                dc->FillGeometry(geoShine_.Get(), br);
                dc->PopLayer();
            }
        }

        br->SetColor(D2dUI::HexColor(0xFFFFFF));
        dc->DrawText(str.appTitle.c_str(), static_cast<UINT32>(str.appTitle.size()), fmtHeader15_5Bold_.Get(), headerTitleRect_, br);

        // Right 8-point star + 4 diagonal corner sparkle rays
        const D2D1_COLOR_F sparkRCol = D2dUI::HexColor(0xF5B32B);
        if (geoSparkR_) {
            br->SetColor(sparkRCol);
            dc->FillGeometry(geoSparkR_.Get(), br);
        }
        constexpr float kOuter = 9.0f, kInner = 6.2f;
        br->SetColor(sparkRCol);
        for (int k = 0; k < 4; ++k) {
            const float dx = (k < 2) ? 1.0f : -1.0f;
            const float dy = (k % 2 == 0) ? 1.0f : -1.0f;
            dc->DrawLine(
                D2D1::Point2F(sparkRCenter_.x + dx * kOuter, sparkRCenter_.y + dy * kOuter),
                D2D1::Point2F(sparkRCenter_.x + dx * kInner, sparkRCenter_.y + dy * kInner),
                br, 1.9f, roundStroke_.Get());
        }
    }

    // Clip to bodyCardRect_ so the evenodd slot figures extending below bodyCardRect_.bottom never reverse-fill,
    // leaving the cutout gaps around the bottom buttons truly transparent like PromptDialog.
    dc->PushAxisAlignedClip(bodyCardRect_, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    const bool pushedBodyLayer = (geoBody_ && bodyLayer_);
    if (pushedBodyLayer) {
        dc->PushLayer(D2D1::LayerParameters(bodyCardRect_, geoBody_.Get()), bodyLayer_.Get());
    }

    // 2. Main Modal Surface
    br->SetColor(pal.bgModal);
    dc->FillRectangle(bodyCardRect_, br);

    // 2. Scrollable Settings Area
    dc->PushAxisAlignedClip(scrollViewportRect_, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    {
        const float innerL = cardRect_.left + kBodyPadX;
        const float innerR = cardRect_.right - kBodyPadX;

        for (size_t i = 0; i < items_.size(); ++i) {
            const auto& item = items_[i];
            const auto& lay = itemLayouts_[i];
            const auto& rt = runtimes_[i];

            const float blockTopScreen = scrollViewportRect_.top + (lay.startsSection ? lay.sectionTopY : lay.rowTopY) - scrollY_;
            const float blockBotScreen = scrollViewportRect_.top + lay.rowBottomY - scrollY_;
            if (blockBotScreen < scrollViewportRect_.top - 10.0f || blockTopScreen > scrollViewportRect_.bottom + 10.0f) {
                continue;
            }

            if (lay.startsSection) {
                float sy = scrollViewportRect_.top + lay.sectionTopY - scrollY_;
                if (i > 0) {
                    // Thick divider with slanted primary accent bar on left
                    br->SetColor(pal.dividerColor);
                    dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(innerL, sy, innerR, sy + 4.0f), 2.0f, 2.0f), br);
                    br->SetColor(pal.primary);
                    dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(innerL, sy, innerL + 56.0f, sy + 4.0f), 2.0f, 2.0f), br);
                    sy += 4.0f + 16.0f;
                }

                // Interactive Section Header Pill (Accent Bar + Title + Optional EXP Badge + Hamburger Glyph)
                const int secIdx = static_cast<int>(item.section);
                const bool secHov = (hoverId_ == ControlId::SectionHeader && hoverIndex_ == secIdx);
                const bool secOpen = (openSectionIdx_ == secIdx);
                const float secFlash = (flashSectionIdx_ == secIdx) ? activeFlashAlpha : 0.0f;
                const float secHint = (secFlash > 0.01f || secOpen) ? 0.0f : sectionHintAlpha;
                const D2D1_RECT_F hdrR{
                    lay.sectionHeaderRect.left,
                    scrollViewportRect_.top + lay.sectionHeaderRect.top - scrollY_,
                    lay.sectionHeaderRect.right,
                    scrollViewportRect_.top + lay.sectionHeaderRect.bottom - scrollY_,
                };
                if (secFlash > 0.01f) {
                    br->SetColor(D2dUI::HexColor(0xF78E1E, 0.28f * secFlash));
                    dc->FillRoundedRectangle(D2D1::RoundedRect(hdrR, 7.0f, 7.0f), br);
                    br->SetColor(D2dUI::HexColor(0xF78E1E, secFlash));
                    dc->DrawRoundedRectangle(D2D1::RoundedRect(hdrR, 7.0f, 7.0f), br, 1.0f);
                } else {
                    const float fillAlpha = std::max((secHov || secOpen) ? 0.12f : 0.0f, 0.26f * secHint);
                    const float strokeAlpha = std::max((secHov || secOpen) ? 0.40f : 0.0f, 0.85f * secHint);
                    if (fillAlpha > 0.005f) {
                        br->SetColor(D2dUI::HexColor(0xF78E1E, fillAlpha));
                        dc->FillRoundedRectangle(D2D1::RoundedRect(hdrR, 7.0f, 7.0f), br);
                        br->SetColor(D2dUI::HexColor(0xF78E1E, strokeAlpha));
                        dc->DrawRoundedRectangle(D2D1::RoundedRect(hdrR, 7.0f, 7.0f), br, 1.0f + 0.3f * secHint);
                    }
                }

                br->SetColor(pal.primary);
                dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(innerL, sy + 3.0f, innerL + 6.0f, sy + 19.0f), 2.0f, 2.0f), br);

                const std::wstring& secTitle = str.sectionTitles[static_cast<size_t>(item.section)];
                br->SetColor((secHov || secOpen)
                    ? pal.primary
                    : D2dUI::LerpColor(pal.textMain, pal.primary, secHint * 0.65f));
                dc->DrawText(
                    secTitle.c_str(),
                    static_cast<UINT32>(secTitle.size()),
                    fmtSection14_5Bold_.Get(),
                    D2D1::RectF(innerL + 14.0f, sy, std::max(innerL + 14.0f, hdrR.right - 22.0f), sy + 22.0f),
                    br);

                if (item.section == SettingSection::Experimental && fmtBadge10Bold_) {
                    const float titleW = D2dUI::MeasureWidth(dwrite_, fmtSection14_5Bold_.Get(), secTitle);
                    const float badgeW = D2dUI::MeasureWidth(dwrite_, fmtBadge10Bold_.Get(), str.expBadge) + 12.0f;
                    const float badgeX = innerL + 14.0f + titleW + 8.0f;
                    if (badgeX + badgeW < hdrR.right - 22.0f) {
                        const D2D1_RECT_F badgeR = D2D1::RectF(badgeX, sy + 3.0f, badgeX + badgeW, sy + 19.0f);
                        br->SetColor(D2dUI::HexColor(0xF5B32B, 0.14f));
                        dc->FillRoundedRectangle(D2D1::RoundedRect(badgeR, 4.0f, 4.0f), br);
                        br->SetColor(D2dUI::HexColor(0xF5B32B, 0.35f));
                        dc->DrawRoundedRectangle(D2D1::RoundedRect(badgeR, 4.0f, 4.0f), br, 1.0f);
                        br->SetColor(pal.gold);
                        dc->DrawText(str.expBadge.c_str(), static_cast<UINT32>(str.expBadge.size()), fmtBadge10Bold_.Get(), badgeR, br);
                    }
                }

                const float iconCx = hdrR.right - 14.0f;
                const float iconCy = sy + 11.0f;
                if (secHint > 0.01f) {
                    br->SetColor(D2dUI::HexColor(0xF78E1E, 0.22f * secHint));
                    dc->FillRoundedRectangle(
                        D2D1::RoundedRect(D2D1::RectF(iconCx - 8.5f, iconCy - 7.5f, iconCx + 8.5f, iconCy + 7.5f), 4.0f, 4.0f),
                        br);
                }
                const D2D1_COLOR_F mutedIcon = D2D1::ColorF(pal.textMuted.r, pal.textMuted.g, pal.textMuted.b, 0.78f);
                br->SetColor((secHov || secOpen) ? pal.primary : D2dUI::LerpColor(mutedIcon, pal.primary, secHint));
                const float barStroke = 1.6f + 0.3f * secHint;
                dc->DrawLine(D2D1::Point2F(iconCx - 5.0f, iconCy - 3.5f), D2D1::Point2F(iconCx + 5.0f, iconCy - 3.5f), br, barStroke, roundStroke_.Get());
                dc->DrawLine(D2D1::Point2F(iconCx - 5.0f, iconCy), D2D1::Point2F(iconCx + 2.5f, iconCy), br, barStroke, roundStroke_.Get());
                dc->DrawLine(D2D1::Point2F(iconCx - 5.0f, iconCy + 3.5f), D2D1::Point2F(iconCx + 5.0f, iconCy + 3.5f), br, barStroke, roundStroke_.Get());
            }

            const float rowTopScreen = scrollViewportRect_.top + lay.rowTopY - scrollY_;
            const float titleBotScreen = scrollViewportRect_.top + lay.titleBottomY - scrollY_;
            const D2D1_RECT_F ctrlR{
                lay.controlRect.left,
                scrollViewportRect_.top + lay.controlRect.top - scrollY_,
                lay.controlRect.right,
                scrollViewportRect_.top + lay.controlRect.bottom - scrollY_,
            };

            // Row Title
            br->SetColor(pal.textMain);
            dc->DrawText(
                item.Title(locale_).c_str(),
                static_cast<UINT32>(item.Title(locale_).size()),
                fmtRowTitle13_5Bold_.Get(),
                D2D1::RectF(innerL, rowTopScreen, ctrlR.left - 12.0f, titleBotScreen),
                br);

            // Row Control
            const int idx = static_cast<int>(i);
            if (item.type == SettingType::Boolean) {
                const float swT = static_cast<float>(std::clamp(rt.boolSpring.x, 0.0, 1.0));
                const bool hov = (hoverId_ == ControlId::BoolSwitch && hoverIndex_ == idx);
                br->SetColor(D2dUI::LerpColor(pal.inputStroke, pal.primary, swT));
                dc->FillRoundedRectangle(D2D1::RoundedRect(ctrlR, 14.0f, 14.0f), br);
                if (hov) {
                    br->SetColor(D2dUI::RgbaColor(255, 255, 255, 0.14f));
                    dc->DrawRoundedRectangle(D2D1::RoundedRect(ctrlR, 14.0f, 14.0f), br, 1.2f);
                }

                // ON / OFF label inside switch
                br->SetColor(D2dUI::HexColor(0xFFFFFF, swT > 0.5f ? 0.92f : 0.85f));
                if (swT >= 0.5f) {
                    dc->DrawText(L"ON", 2, fmtSwitchTag9Bold_.Get(), D2D1::RectF(ctrlR.left + 4.0f, ctrlR.top, ctrlR.left + 26.0f, ctrlR.bottom), br);
                } else {
                    dc->DrawText(L"OFF", 3, fmtSwitchTag9Bold_.Get(), D2D1::RectF(ctrlR.right - 27.0f, ctrlR.top, ctrlR.right - 3.0f, ctrlR.bottom), br);
                }

                const float thumbCx = ctrlR.left + 14.0f + swT * 24.0f;
                const float thumbCy = (ctrlR.top + ctrlR.bottom) * 0.5f;
                br->SetColor(D2dUI::HexColor(0xFFFFFF));
                dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(thumbCx, thumbCy), 11.0f, 11.0f), br);
            } else if (item.type == SettingType::Select) {
                const bool isOpen = (openDropdownIdx_ == idx);
                const bool hov = (hoverId_ == ControlId::SelectTrigger && hoverIndex_ == idx);
                br->SetColor(pal.inputBg);
                dc->FillRoundedRectangle(D2D1::RoundedRect(ctrlR, 8.0f, 8.0f), br);
                br->SetColor((isOpen || hov) ? pal.primary : pal.inputStroke);
                dc->DrawRoundedRectangle(D2D1::RoundedRect(ctrlR, 8.0f, 8.0f), br, 1.5f);

                std::wstring selLabel;
                for (const auto& opt : item.options) {
                    if (opt.value == item.intVal) {
                        selLabel = opt.Label(locale_);
                        break;
                    }
                }
                br->SetColor(pal.textMain);
                if (fmtSelect12_5Semi_) {
                    dc->DrawText(
                        selLabel.c_str(),
                        static_cast<UINT32>(selLabel.size()),
                        fmtSelect12_5Semi_.Get(),
                        D2D1::RectF(ctrlR.left + 10.0f, ctrlR.top, ctrlR.right - 24.0f, ctrlR.bottom),
                        br,
                        D2D1_DRAW_TEXT_OPTIONS_CLIP);
                }

                if (geoChevron_) {
                    D2D1_MATRIX_3X2_F prev{};
                    dc->GetTransform(&prev);
                    const float cx = ctrlR.right - 13.0f;
                    const float cy = (ctrlR.top + ctrlR.bottom) * 0.5f;
                    dc->SetTransform(
                        D2D1::Matrix3x2F::Translation(cx - 5.0f, cy - 2.5f) *
                        D2D1::Matrix3x2F::Rotation(isOpen ? 180.0f : 0.0f, D2D1::Point2F(cx, cy)) *
                        prev);
                    br->SetColor(pal.textMuted);
                    dc->DrawGeometry(geoChevron_.Get(), br, 1.6f, roundStroke_.Get());
                    dc->SetTransform(prev);
                }
            } else {
                const bool activeBox = rt.edit.focused || rt.scrubbing;
                const bool boxHov = ((hoverId_ == ControlId::NumGrip || hoverId_ == ControlId::NumInput) && hoverIndex_ == idx);
                br->SetColor(pal.inputBg);
                dc->FillRoundedRectangle(D2D1::RoundedRect(ctrlR, 8.0f, 8.0f), br);
                br->SetColor(activeBox ? pal.primary : (boxHov ? pal.gold : pal.inputStroke));
                dc->DrawRoundedRectangle(D2D1::RoundedRect(ctrlR, 8.0f, 8.0f), br, 1.5f);

                const D2D1_RECT_F gripR{
                    lay.gripRect.left,
                    scrollViewportRect_.top + lay.gripRect.top - scrollY_,
                    lay.gripRect.right,
                    scrollViewportRect_.top + lay.gripRect.bottom - scrollY_,
                };
                const D2D1_RECT_F inpR{
                    lay.numInputRect.left + 2.0f,
                    scrollViewportRect_.top + lay.numInputRect.top - scrollY_,
                    lay.numInputRect.right - 8.0f,
                    scrollViewportRect_.top + lay.numInputRect.bottom - scrollY_,
                };

                // Borderless inset elastic scrub grip
                dc->PushAxisAlignedClip(D2D1::RectF(ctrlR.left + 1.5f, ctrlR.top + 1.5f, ctrlR.right - 1.5f, ctrlR.bottom - 1.5f), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
                {
                    D2D1_MATRIX_3X2_F prev{};
                    dc->GetTransform(&prev);
                    const float sxOff = static_cast<float>(rt.gripSpring.x);
                    const float norm = std::clamp(std::abs(sxOff) / 5.0f, 0.0f, 1.0f);
                    const float originX = (sxOff >= 0.0f) ? gripR.right : gripR.left;
                    const float originY = (gripR.top + gripR.bottom) * 0.5f;
                    dc->SetTransform(
                        D2D1::Matrix3x2F::Scale(1.0f - norm * 0.08f, 1.0f + norm * 0.06f, D2D1::Point2F(originX, originY)) *
                        D2D1::Matrix3x2F::Translation(sxOff, 0.0f) *
                        prev);

                    const bool gripHov = (hoverId_ == ControlId::NumGrip && hoverIndex_ == idx);
                    br->SetColor(rt.scrubbing
                        ? D2dUI::HexColor(0xF78E1E, 0.22f)
                        : (gripHov ? pal.btnBg : D2dUI::RgbaColor(128, 128, 128, 0.12f)));
                    dc->FillRoundedRectangle(D2D1::RoundedRect(gripR, 5.0f, 5.0f), br);

                    br->SetColor(rt.scrubbing ? pal.primary : pal.textMuted);
                    const float gx = (gripR.left + gripR.right) * 0.5f;
                    const float gy = (gripR.top + gripR.bottom) * 0.5f;
                    dc->DrawLine(D2D1::Point2F(gx - 2.5f, gy - 4.0f), D2D1::Point2F(gx - 2.5f, gy + 4.0f), br, 1.3f, roundStroke_.Get());
                    dc->DrawLine(D2D1::Point2F(gx + 2.5f, gy - 4.0f), D2D1::Point2F(gx + 2.5f, gy + 4.0f), br, 1.3f, roundStroke_.Get());
                    dc->SetTransform(prev);
                }
                dc->PopAxisAlignedClip();

                const std::wstring disp = rt.edit.focused ? rt.edit.text : FormatNumberItem(item);
                if (fmtControl12_5Semi_) {
                    fmtControl12_5Semi_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
                    D2dUI::DrawTextEditContents(
                        dc, dwrite_, fmtControl12_5Semi_.Get(), br, rt.edit, disp, inpR, pal.primary, 1.0f, now, 6.0f, pal.textMain);
                    fmtControl12_5Semi_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                }
            }

            // Description Text
            if (lay.descLayout) {
                const float descScreenY = scrollViewportRect_.top + lay.descTopY - scrollY_;
                br->SetColor(pal.textMuted);
                dc->DrawTextLayout(D2D1::Point2F(innerL, descScreenY), lay.descLayout.Get(), br);
            }
        }

        // Scrollbar Thumb
        if (scrollThumbRect_.bottom > scrollThumbRect_.top) {
            const bool thumbActive = draggingScrollThumb_ || (hoverId_ == ControlId::ScrollThumb);
            br->SetColor(thumbActive ? pal.primary : pal.inputStroke);
            dc->FillRoundedRectangle(D2D1::RoundedRect(scrollThumbRect_, 2.5f, 2.5f), br);
        }
    }
    dc->PopAxisAlignedClip();

    // 4. Subtle bottom scroll-edge fade above the cutout slots
    if (scrollFadeGrad_) {
        dc->FillRectangle(
            D2D1::RectF(scrollViewportRect_.left, scrollViewportRect_.bottom - 14.0f, scrollViewportRect_.right, scrollViewportRect_.bottom),
            scrollFadeGrad_.Get());
    }

    // 4b. Pinned Top-Right Content Menu Trigger (rounded-square ghost tile + 3-bar menu icon)
    {
        const bool menuHov = (hoverId_ == ControlId::MenuFab);
        const bool menuPrs = (pressedId_ == ControlId::MenuFab);
        const bool active = menuHov || menuOpen_;
        const D2D1_ROUNDED_RECT tileRR = D2D1::RoundedRect(menuFabRect_, 8.0f, 8.0f);

        br->SetColor(active
            ? D2dUI::HexColor(0xF78E1E, menuPrs ? 0.22f : 0.13f)
            : pal.inputBg);
        dc->FillRoundedRectangle(tileRR, br);

        br->SetColor(active
            ? D2dUI::HexColor(0xF78E1E, 0.60f)
            : pal.dividerColor);
        dc->DrawRoundedRectangle(tileRR, br, 1.1f);

        const float cx = (menuFabRect_.left + menuFabRect_.right) * 0.5f;
        const float cy = (menuFabRect_.top + menuFabRect_.bottom) * 0.5f + (menuPrs ? 0.5f : 0.0f);
        br->SetColor(active ? pal.primary : pal.textMuted);
        dc->DrawLine(D2D1::Point2F(cx - 6.5f, cy - 4.5f), D2D1::Point2F(cx + 6.5f, cy - 4.5f), br, 2.0f, roundStroke_.Get());
        dc->DrawLine(D2D1::Point2F(cx - 3.5f, cy), D2D1::Point2F(cx + 6.5f, cy), br, 2.0f, roundStroke_.Get());
        dc->DrawLine(D2D1::Point2F(cx - 6.5f, cy + 4.5f), D2D1::Point2F(cx + 6.5f, cy + 4.5f), br, 2.0f, roundStroke_.Get());
    }

    // 5. Open Select Dropdown Popup
    if (openDropdownIdx_ >= 0 && openDropdownIdx_ < static_cast<int>(items_.size())) {
        const auto& item = items_[openDropdownIdx_];
        br->SetColor(D2dUI::RgbaColor(0, 0, 0, 0.24f));
        dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(dropdownRect_.left + 1.0f, dropdownRect_.top + 4.0f, dropdownRect_.right + 1.0f, dropdownRect_.bottom + 4.0f), 10.0f, 10.0f), br);
        br->SetColor(pal.popupBg);
        dc->FillRoundedRectangle(D2D1::RoundedRect(dropdownRect_, 10.0f, 10.0f), br);
        br->SetColor(pal.primary);
        dc->DrawRoundedRectangle(D2D1::RoundedRect(dropdownRect_, 10.0f, 10.0f), br, 1.4f);

        for (size_t k = 0; k < item.options.size() && k < dropdownOptionRects_.size(); ++k) {
            const D2D1_RECT_F optR = dropdownOptionRects_[k];
            const bool isSel = (item.options[k].value == item.intVal);
            const bool isHov = (hoverId_ == ControlId::SelectOptionItem && hoverSubIndex_ == static_cast<int>(k));
            if (isSel || isHov) {
                br->SetColor(isSel ? D2dUI::HexColor(0xF78E1E, 0.16f) : pal.btnBg);
                dc->FillRoundedRectangle(D2D1::RoundedRect(optR, 6.0f, 6.0f), br);
            }
            br->SetColor(isSel ? pal.primary : pal.textMain);
            const std::wstring& optLbl = item.options[k].Label(locale_);
            if (fmtSelect12_5Semi_) {
                dc->DrawText(
                    optLbl.c_str(),
                    static_cast<UINT32>(optLbl.size()),
                    fmtSelect12_5Semi_.Get(),
                    D2D1::RectF(optR.left + 10.0f, optR.top, optR.right - 24.0f, optR.bottom),
                    br,
                    D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }

            if (isSel && geoCheck_) {
                D2D1_MATRIX_3X2_F prev{};
                dc->GetTransform(&prev);
                const float midY = (optR.top + optR.bottom) * 0.5f;
                dc->SetTransform(D2D1::Matrix3x2F::Translation(optR.right - 18.0f, midY - 4.75f) * prev);
                br->SetColor(pal.primary);
                dc->DrawGeometry(geoCheck_.Get(), br, 1.8f, roundStroke_.Get());
                dc->SetTransform(prev);
            }
        }
    }

    // 5b. Open Section Hamburger Navigation Menu Popup
    if (openSectionIdx_ >= 0 && openSectionIdx_ < static_cast<int>(kSectionCount)) {
        br->SetColor(D2dUI::RgbaColor(0, 0, 0, 0.28f));
        dc->FillRoundedRectangle(
            D2D1::RoundedRect(
                D2D1::RectF(sectionMenuRect_.left + 1.0f, sectionMenuRect_.top + 5.0f, sectionMenuRect_.right + 1.0f, sectionMenuRect_.bottom + 5.0f),
                12.0f, 12.0f),
            br);
        br->SetColor(pal.popupBg);
        dc->FillRoundedRectangle(D2D1::RoundedRect(sectionMenuRect_, 12.0f, 12.0f), br);
        br->SetColor(pal.primary);
        dc->DrawRoundedRectangle(D2D1::RoundedRect(sectionMenuRect_, 12.0f, 12.0f), br, 1.4f);

        for (size_t k = 0; k < kSectionCount; ++k) {
            const D2D1_RECT_F itemR = sectionMenuItemRects_[k];
            const bool isCur = (static_cast<int>(k) == openSectionIdx_);
            const bool isHov = (hoverId_ == ControlId::SectionMenuItem && hoverIndex_ == static_cast<int>(k));
            if (isCur || isHov) {
                br->SetColor(isCur ? D2dUI::HexColor(0xF78E1E, 0.16f) : pal.btnBg);
                dc->FillRoundedRectangle(D2D1::RoundedRect(itemR, 7.0f, 7.0f), br);
            }

            const float midY = (itemR.top + itemR.bottom) * 0.5f;
            br->SetColor((isCur || isHov) ? pal.primary : pal.dividerColor);
            dc->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(itemR.left + 8.0f, midY - 6.0f, itemR.left + 12.0f, midY + 6.0f), 2.0f, 2.0f),
                br);

            br->SetColor(isCur ? pal.primary : pal.textMain);
            const std::wstring& secLbl = str.sectionTitles[k];
            if (fmtSelect12_5Semi_) {
                dc->DrawText(
                    secLbl.c_str(),
                    static_cast<UINT32>(secLbl.size()),
                    fmtSelect12_5Semi_.Get(),
                    D2D1::RectF(itemR.left + 20.0f, itemR.top, itemR.right - 28.0f, itemR.bottom),
                    br,
                    D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }

            if (fmtBadge10Bold_) {
                wchar_t cntBuf[16]{};
                std::swprintf(cntBuf, 16, L"%d", sectionCounts_[k]);
                br->SetColor(pal.textMuted);
                dc->DrawText(
                    cntBuf,
                    static_cast<UINT32>(std::wcslen(cntBuf)),
                    fmtBadge10Bold_.Get(),
                    D2D1::RectF(itemR.right - 28.0f, itemR.top, itemR.right - 6.0f, itemR.bottom),
                    br);
            }
        }
    }

    // 6. Floating Menu Popup
    if (menuOpen_) {
        br->SetColor(D2dUI::RgbaColor(0, 0, 0, 0.24f));
        dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(menuRect_.left + 1.0f, menuRect_.top + 4.0f, menuRect_.right + 1.0f, menuRect_.bottom + 4.0f), 12.0f, 12.0f), br);
        br->SetColor(pal.popupBg);
        dc->FillRoundedRectangle(D2D1::RoundedRect(menuRect_, 12.0f, 12.0f), br);
        br->SetColor(lightMode_ ? pal.inputStroke : D2dUI::HexColor(0xF78E1E, 0.40f));
        dc->DrawRoundedRectangle(D2D1::RoundedRect(menuRect_, 12.0f, 12.0f), br, 1.4f);

        const std::array<std::wstring, 5> labels = {
            lightMode_ ? str.menuDark : str.menuLight,
            str.menuLangSwitch,
            str.menuRefresh,
            str.menuReset,
            str.menuAbout,
        };
        for (int i = 0; i < 5; ++i) {
            const bool hov = (hoverId_ == ControlId::MenuItem && hoverIndex_ == i);
            if (hov) {
                br->SetColor(pal.btnBg);
                dc->FillRoundedRectangle(D2D1::RoundedRect(menuItemRects_[i], 7.0f, 7.0f), br);
            }
            br->SetColor(hov ? pal.primary : pal.textMain);
            dc->DrawText(
                labels[i].c_str(),
                static_cast<UINT32>(labels[i].size()),
                fmtMenu13Bold_.Get(),
                D2D1::RectF(menuItemRects_[i].left + 12.0f, menuItemRects_[i].top, menuItemRects_[i].right - 12.0f, menuItemRects_[i].bottom),
                br);
        }
    }

    // 7. Overlay Modal (Saved / About)
    if (modal_.visible) {
        br->SetColor(pal.overlayBackdrop);
        dc->FillRectangle(bodyCardRect_, br);

        br->SetColor(pal.popupBg);
        dc->FillRoundedRectangle(D2D1::RoundedRect(modal_.boxRect, 12.0f, 12.0f), br);
        br->SetColor(lightMode_ ? pal.inputStroke : D2dUI::HexColor(0xF78E1E, 0.45f));
        dc->DrawRoundedRectangle(D2D1::RoundedRect(modal_.boxRect, 12.0f, 12.0f), br, 1.4f);

        br->SetColor(pal.primary);
        dc->DrawText(
            modal_.title.c_str(),
            static_cast<UINT32>(modal_.title.size()),
            fmtModalTitle15Bold_.Get(),
            D2D1::RectF(modal_.boxRect.left + 22.0f, modal_.boxRect.top + 18.0f, modal_.boxRect.right - 22.0f, modal_.boxRect.top + 42.0f),
            br);

        br->SetColor(pal.textMain);
        dc->DrawText(
            modal_.message.c_str(),
            static_cast<UINT32>(modal_.message.size()),
            fmtModalBody13_.Get(),
            D2D1::RectF(modal_.boxRect.left + 22.0f, modal_.boxRect.top + 52.0f, modal_.boxRect.right - 22.0f, modal_.closeBtnRect.top - 12.0f),
            br);

        const bool btnHov = (hoverId_ == ControlId::ModalCloseBtn);
        br->SetColor(btnHov ? pal.primary : pal.btnBg);
        dc->FillRoundedRectangle(D2D1::RoundedRect(modal_.closeBtnRect, 18.0f, 18.0f), br);
        br->SetColor(btnHov ? D2dUI::HexColor(0xFFFFFF) : pal.textMain);
        dc->DrawText(
            str.closeBtn.c_str(),
            static_cast<UINT32>(str.closeBtn.size()),
            fmtSave15Bold_.Get(),
            modal_.closeBtnRect,
            br);
    }

    const bool toastAnim = toast_.StepAndDraw(dc, dwrite_, fmtToast12Semi_.Get(), br, D2D1::RectF(bodyCardRect_.left, bodyCardRect_.top + 14.0f, bodyCardRect_.right, bodyCardRect_.bottom), now);

    if (pushedBodyLayer) {
        dc->PopLayer();
    }
    dc->PopAxisAlignedClip();

    // 8. Overhanging Bottom Capsule Buttons (Left: Save & Apply orange pill, Right: Close white/dark pill)
    {
        constexpr float pillRad = kBtnHeight * 0.5f;
        const float innerRad = pillRad - 2.5f;

        // Left: Save Pill Button (PromptDialog OK capsule)
        const bool saveHov = (hoverId_ == ControlId::SaveBtn);
        const bool savePrs = (pressedId_ == ControlId::SaveBtn);
        D2D1_RECT_F saveR = saveBtnRect_;
        if (savePrs) {
            saveR.top += 1.5f;
            saveR.bottom += 1.5f;
        }
        DrawPillShadowAndText(dc, br, saveR, pillRad);
        static const D2D1_GRADIENT_STOP kSaveBorderStops[] = {
            {0.00f, D2dUI::HexColor(0xFFC94F)},
            {0.55f, D2dUI::HexColor(0xF78E1E)},
            {1.00f, D2dUI::HexColor(0xE04A17)},
        };
        if (auto borderGrad = D2dUI::MakeLinearGradient(
                dc,
                D2D1::Point2F(saveR.left, saveR.top),
                D2D1::Point2F(saveR.left, saveR.bottom),
                kSaveBorderStops, 3)) {
            dc->FillRoundedRectangle(D2D1::RoundedRect(saveR, pillRad, pillRad), borderGrad.Get());
        }
        const D2D1_RECT_F saveInner{saveR.left + 2.5f, saveR.top + 2.5f, saveR.right - 2.5f, saveR.bottom - 2.5f};
        static const D2D1_GRADIENT_STOP kSaveFillStops[] = {
            {0.00f, D2dUI::HexColor(0xFF5636)},
            {0.36f, D2dUI::HexColor(0xFF792D)},
            {0.67f, D2dUI::HexColor(0xFFA223)},
            {1.00f, D2dUI::HexColor(0xFFB327)},
        };
        if (auto saveGrad = D2dUI::MakeLinearGradient(
                dc,
                D2D1::Point2F(saveR.left, saveR.bottom),
                D2D1::Point2F(saveR.right, saveR.top),
                kSaveFillStops, 4)) {
            dc->FillRoundedRectangle(D2D1::RoundedRect(saveInner, innerRad, innerRad), saveGrad.Get());
        }
        const float hlH = (saveInner.bottom - saveInner.top) * 0.14f;
        const D2D1_GRADIENT_STOP kSaveHlStops[] = {
            {0.00f, D2dUI::HexColor(0xFFDD90, 0.58f)},
            {0.45f, D2dUI::HexColor(0xFFDD90, 0.18f)},
            {1.00f, D2dUI::HexColor(0xFFDD90, 0.00f)},
        };
        if (auto hlGrad = D2dUI::MakeLinearGradient(
                dc,
                D2D1::Point2F(saveInner.left, saveInner.top),
                D2D1::Point2F(saveInner.left, saveInner.top + hlH),
                kSaveHlStops, 3)) {
            dc->FillRoundedRectangle(D2D1::RoundedRect(saveInner, innerRad, innerRad), hlGrad.Get());
        }
        if (saveHov && !savePrs) {
            br->SetColor(D2dUI::HexColor(0xFFFFFF, 0.08f));
            dc->FillRoundedRectangle(D2D1::RoundedRect(saveInner, innerRad, innerRad), br);
        }
        br->SetColor(D2dUI::HexColor(0xFFFFFF));
        dc->DrawText(str.saveBtn.c_str(), static_cast<UINT32>(str.saveBtn.size()), fmtSave15Bold_.Get(), saveR, br);

        // Right: Close Pill Button (PromptDialog White capsule in Light Mode; dark capsule in Dark Mode)
        const bool closeHov = (hoverId_ == ControlId::CloseBtn);
        const bool closePrs = (pressedId_ == ControlId::CloseBtn);
        D2D1_RECT_F closeR = closeBtnRect_;
        if (closePrs) {
            closeR.top += 1.5f;
            closeR.bottom += 1.5f;
        }
        DrawPillShadowAndText(dc, br, closeR, pillRad);
        const D2D1_RECT_F closeInner{closeR.left + 2.5f, closeR.top + 2.5f, closeR.right - 2.5f, closeR.bottom - 2.5f};
        if (lightMode_) {
            static const D2D1_GRADIENT_STOP kCloseBorderStops[] = {
                {0.00f, D2dUI::HexColor(0xFDFEFF)},
                {0.55f, D2dUI::HexColor(0xCFD6DA)},
                {1.00f, D2dUI::HexColor(0x878F97)},
            };
            if (auto cBorder = D2dUI::MakeLinearGradient(
                    dc,
                    D2D1::Point2F(closeR.left, closeR.top),
                    D2D1::Point2F(closeR.left, closeR.bottom),
                    kCloseBorderStops, 3)) {
                dc->FillRoundedRectangle(D2D1::RoundedRect(closeR, pillRad, pillRad), cBorder.Get());
            }
            static const D2D1_GRADIENT_STOP kCloseFillStops[] = {
                {0.00f, D2dUI::HexColor(0xFFFFFF)},
                {0.60f, D2dUI::HexColor(0xFDFDFD)},
                {1.00f, D2dUI::HexColor(0xEEF1F1)},
            };
            if (auto cFill = D2dUI::MakeLinearGradient(
                    dc,
                    D2D1::Point2F(closeR.left, closeR.top),
                    D2D1::Point2F(closeR.left, closeR.bottom),
                    kCloseFillStops, 3)) {
                dc->FillRoundedRectangle(D2D1::RoundedRect(closeInner, innerRad, innerRad), cFill.Get());
            }
            const float cHlH = (closeInner.bottom - closeInner.top) * 0.14f;
            static const D2D1_GRADIENT_STOP kCloseHlStops[] = {
                {0.00f, D2dUI::HexColor(0xFFFFFF, 0.70f)},
                {0.40f, D2dUI::HexColor(0xFFFFFF, 0.25f)},
                {1.00f, D2dUI::HexColor(0xFFFFFF, 0.00f)},
            };
            if (auto cHl = D2dUI::MakeLinearGradient(
                    dc,
                    D2D1::Point2F(closeInner.left, closeInner.top),
                    D2D1::Point2F(closeInner.left, closeInner.top + cHlH),
                    kCloseHlStops, 3)) {
                dc->FillRoundedRectangle(D2D1::RoundedRect(closeInner, innerRad, innerRad), cHl.Get());
            }
            if (closeHov && !closePrs) {
                br->SetColor(D2dUI::HexColor(0xFFFFFF, 0.18f));
                dc->FillRoundedRectangle(D2D1::RoundedRect(closeInner, innerRad, innerRad), br);
            }
            br->SetColor(D2dUI::HexColor(0x383838));
        } else {
            br->SetColor(closeHov ? pal.primary : pal.inputStroke);
            dc->FillRoundedRectangle(D2D1::RoundedRect(closeR, pillRad, pillRad), br);
            br->SetColor(pal.btnBg);
            dc->FillRoundedRectangle(D2D1::RoundedRect(closeInner, innerRad, innerRad), br);
            br->SetColor(pal.textMain);
        }
        dc->DrawText(str.closeBtn.c_str(), static_cast<UINT32>(str.closeBtn.size()), fmtSave15Bold_.Get(), closeR, br);
    }

    return anyAnim || toastAnim;
}

const ConfigView::HitZone* ConfigView::HitTest(D2D1_POINT_2F pt) const {
    for (const auto& z : hitZones_) {
        if (D2dUI::ContainsPt(z.rect, pt)) {
            return &z;
        }
    }
    return nullptr;
}

void ConfigView::UpdateHover(D2D1_POINT_2F pt) {
    const HitZone* zone = HitTest(pt);
    const ControlId nextId = zone ? zone->id : ControlId::None;
    const int nextIdx = zone ? zone->index : -1;
    const int nextSub = zone ? zone->subIndex : -1;
    if (hoverId_ != nextId || hoverIndex_ != nextIdx || hoverSubIndex_ != nextSub) {
        hoverId_ = nextId;
        hoverIndex_ = nextIdx;
        hoverSubIndex_ = nextSub;
        RequestRender();
    }
}

void ConfigView::ApplyScrollY(float nextY) {
    const float vpH = scrollViewportRect_.bottom - scrollViewportRect_.top;
    const float maxScroll = std::max(0.0f, contentHeight_ - vpH);
    const float clamped = std::clamp(nextY, 0.0f, maxScroll);
    if (std::abs(clamped - scrollY_) < 0.1f) return;
    scrollY_ = clamped;
    CloseDropdown();
    CloseSectionMenu();
    RebuildHitZones();
    RequestRender();
}

void ConfigView::SetScrollY(float nextY) {
    scrollAnimActive_ = false;
    ApplyScrollY(nextY);
}

void ConfigView::ScrollBy(float deltaY) {
    SetScrollY(scrollY_ + deltaY);
}

void ConfigView::OpenDropdown(int itemIndex) {
    if (openDropdownIdx_ == itemIndex) {
        CloseDropdown();
        return;
    }
    openDropdownIdx_ = itemIndex;
    menuOpen_ = false;
    openSectionIdx_ = -1;
    RebuildHitZones();
    RequestRender();
}

void ConfigView::CloseDropdown() {
    if (openDropdownIdx_ < 0) return;
    openDropdownIdx_ = -1;
    RebuildHitZones();
    RequestRender();
}

void ConfigView::OpenSectionMenu(int sectionIdx) {
    if (sectionIdx < 0 || sectionIdx >= static_cast<int>(kSectionCount)) return;
    if (openSectionIdx_ == sectionIdx) {
        CloseSectionMenu();
        return;
    }
    openSectionIdx_ = sectionIdx;
    sectionHintActive_ = false;
    menuOpen_ = false;
    openDropdownIdx_ = -1;
    RebuildHitZones();
    RequestRender();
}

void ConfigView::CloseSectionMenu() {
    if (openSectionIdx_ < 0) return;
    openSectionIdx_ = -1;
    RebuildHitZones();
    RequestRender();
}

void ConfigView::ScrollToSection(int sectionIdx) {
    if (sectionIdx < 0 || sectionIdx >= static_cast<int>(kSectionCount)) return;
    const float vpH = scrollViewportRect_.bottom - scrollViewportRect_.top;
    const float maxScroll = std::max(0.0f, contentHeight_ - vpH);
    const float targetY = std::clamp(sectionScrollYs_[static_cast<size_t>(sectionIdx)], 0.0f, maxScroll);
    scrollAnimFromY_ = scrollY_;
    scrollAnimToY_ = targetY;
    scrollAnimStart_ = std::chrono::steady_clock::now();
    scrollAnimActive_ = std::abs(scrollAnimToY_ - scrollAnimFromY_) >= 0.5f;
    sectionHintActive_ = false;
    flashSectionIdx_ = sectionIdx;
    flashSectionStart_ = scrollAnimStart_;
    RequestRender();
}

void ConfigView::SetMenuOpen(bool open) {
    if (menuOpen_ == open) return;
    menuOpen_ = open;
    if (open) {
        openDropdownIdx_ = -1;
        openSectionIdx_ = -1;
    }
    RebuildHitZones();
    RequestRender();
}

void ConfigView::ShowModal(const std::wstring& title, const std::wstring& message) {
    modal_.visible = true;
    modal_.title = title;
    modal_.message = message;
    menuOpen_ = false;
    openDropdownIdx_ = -1;
    openSectionIdx_ = -1;
    BlurAllNumberEdits(true);
    RebuildHitZones();
    RequestRender();
}

void ConfigView::CloseModal() {
    if (!modal_.visible) return;
    modal_.visible = false;
    RebuildHitZones();
    RequestRender();
}

void ConfigView::OnBoolToggled(int itemIndex, bool val) {
    if (itemIndex < 0 || itemIndex >= static_cast<int>(items_.size())) return;
    auto& item = items_[itemIndex];
    item.boolVal = val;
    runtimes_[itemIndex].boolSpring.AnimateTo(val ? 1.0 : 0.0);
    RequestRender();
}

void ConfigView::OnSelectChosen(int itemIndex, int val) {
    if (itemIndex < 0 || itemIndex >= static_cast<int>(items_.size())) return;
    auto& item = items_[itemIndex];
    item.intVal = val;
    CloseDropdown();
}

void ConfigView::ApplyNumericValue(int itemIndex, float val) {
    if (itemIndex < 0 || itemIndex >= static_cast<int>(items_.size())) return;
    auto& item = items_[itemIndex];
    if (item.type == SettingType::Integer) {
        const int clamped = std::clamp(static_cast<int>(std::lround(val)), static_cast<int>(item.minVal), static_cast<int>(item.maxVal));
        item.intVal = clamped;
    } else {
        const float snapped = D2dUI::SnapByStep(val, item.minVal, item.maxVal, item.step);
        item.floatVal = snapped;
    }
    if (!runtimes_[itemIndex].edit.focused) {
        runtimes_[itemIndex].edit.text = FormatNumberItem(item);
    }
    RequestRender();
}

int ConfigView::EditingItemIndex() const {
    for (size_t i = 0; i < runtimes_.size(); ++i) {
        if (runtimes_[i].edit.focused) return static_cast<int>(i);
    }
    return -1;
}

void ConfigView::BeginNumberEdit(int itemIndex) {
    if (itemIndex < 0 || itemIndex >= static_cast<int>(items_.size())) return;
    const bool wasEditing = (EditingItemIndex() >= 0);
    BlurAllNumberEdits(true, false);
    runtimes_[itemIndex].edit.BeginFocus(FormatNumberItem(items_[itemIndex]));
    if (!wasEditing && callbacks_.onInputFocus) callbacks_.onInputFocus(true);
    RequestRender();
}

void ConfigView::CommitNumberEdit(int itemIndex, bool blurAfter, bool notifyFocusLoss) {
    if (itemIndex < 0 || itemIndex >= static_cast<int>(items_.size())) return;
    auto& item = items_[itemIndex];
    auto& edit = runtimes_[itemIndex].edit;
    wchar_t* endPtr = nullptr;
    const double parsed = std::wcstod(edit.text.c_str(), &endPtr);
    if (!edit.text.empty() && endPtr != edit.text.c_str() && *endPtr == L'\0' && std::isfinite(parsed)) {
        if (item.type == SettingType::Integer) {
            item.intVal = std::clamp(static_cast<int>(std::lround(parsed)), static_cast<int>(item.minVal), static_cast<int>(item.maxVal));
        } else {
            item.floatVal = std::clamp(static_cast<float>(parsed), item.minVal, item.maxVal);
        }
    }
    if (blurAfter) {
        edit.Blur(FormatNumberItem(item));
        if (notifyFocusLoss && EditingItemIndex() < 0 && callbacks_.onInputFocus) {
            callbacks_.onInputFocus(false);
        }
    }
    RequestRender();
}

void ConfigView::CancelNumberEdit(int itemIndex, bool notifyFocusLoss) {
    if (itemIndex < 0 || itemIndex >= static_cast<int>(items_.size())) return;
    runtimes_[itemIndex].edit.Blur(FormatNumberItem(items_[itemIndex]));
    if (notifyFocusLoss && EditingItemIndex() < 0 && callbacks_.onInputFocus) {
        callbacks_.onInputFocus(false);
    }
    RequestRender();
}

void ConfigView::BlurAllNumberEdits(bool commit, bool notifyFocusLoss) {
    const bool wasEditing = (EditingItemIndex() >= 0);
    for (int i = 0; i < static_cast<int>(runtimes_.size()); ++i) {
        if (!runtimes_[i].edit.focused) continue;
        if (commit) CommitNumberEdit(i, true, false);
        else CancelNumberEdit(i, false);
    }
    if (wasEditing && notifyFocusLoss && EditingItemIndex() < 0 && callbacks_.onInputFocus) {
        callbacks_.onInputFocus(false);
    }
}

bool ConfigView::HandleNumberKeyDown(WPARAM vk) {
    const int idx = EditingItemIndex();
    if (idx < 0) return false;
    auto& item = items_[idx];
    auto& edit = runtimes_[idx].edit;

    if (vk == VK_RETURN) {
        CommitNumberEdit(idx, true);
        return true;
    }
    if (vk == VK_ESCAPE) {
        CancelNumberEdit(idx);
        return true;
    }

    const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    if (vk == VK_UP || vk == VK_DOWN) {
        const float dir = (vk == VK_UP) ? 1.0f : -1.0f;
        const float cur = (item.type == SettingType::Integer) ? static_cast<float>(item.intVal) : item.floatVal;
        ApplyNumericValue(idx, cur + dir * item.step);
        edit.BeginFocus(FormatNumberItem(item));
        return true;
    }

    bool changed = false;
    if (edit.HandleNavigationKey(vk, ctrl, changed)) {
        if (changed) CommitNumberEdit(idx, false);
        else RequestRender();
        return true;
    }
    return true;
}

bool ConfigView::HandleNumberChar(wchar_t ch) {
    const int idx = EditingItemIndex();
    if (idx < 0) return false;
    const auto& item = items_[idx];
    auto& edit = runtimes_[idx].edit;

    const bool isDigit = (ch >= L'0' && ch <= L'9');
    const bool isMinus = (ch == L'-' && item.minVal < 0.0f);
    const bool isDot = (ch == L'.' && item.type == SettingType::Decimal);
    if (!isDigit && !isMinus && !isDot) {
        return ch >= 0x20;
    }

    edit.DeleteSelection();
    if (isMinus && (edit.caret != 0 || edit.text.find(L'-') != std::wstring::npos)) return true;
    if (isDot && edit.text.find(L'.') != std::wstring::npos) return true;

    if (edit.text.size() < 7) {
        edit.text.insert(edit.caret, 1, ch);
        ++edit.caret;
        edit.blinkOrigin = std::chrono::steady_clock::now();
        CommitNumberEdit(idx, false);
    }
    return true;
}

HCURSOR ConfigView::QueryCursor(D2D1_POINT_2F ptDip) const {
    if (activeScrubIdx_ >= 0) return cursorSizeWe_;
    const HitZone* zone = HitTest(ptDip);
    if (!zone) return cursorArrow_;
    if (zone->id == ControlId::NumGrip) return cursorSizeWe_;
    if (zone->id == ControlId::NumInput) return cursorIBeam_;
    return cursorArrow_;
}

bool ConfigView::HandleInput(HWND, UINT msg, WPARAM wParam, LPARAM lParam, D2D1_POINT_2F ptDip) {
    if (msg == WM_MOUSEMOVE) {
        if (draggingScrollThumb_) {
            const float vpH = scrollViewportRect_.bottom - scrollViewportRect_.top;
            const float maxScroll = std::max(0.0f, contentHeight_ - vpH);
            const float trackH = std::max(20.0f, vpH - 12.0f);
            const float thumbH = std::max(28.0f, trackH * (vpH / std::max(1.0f, contentHeight_)));
            const float usable = std::max(1.0f, trackH - thumbH);
            const float dy = ptDip.y - scrollDragStartY_;
            SetScrollY(scrollDragStartOffset_ + (dy / usable) * maxScroll);
            return true;
        }

        if (activeScrubIdx_ >= 0 && activeScrubIdx_ < static_cast<int>(items_.size())) {
            auto& item = items_[activeScrubIdx_];
            auto& rt = runtimes_[activeScrubIdx_];
            const float totalDx = ptDip.x - rt.dragStartX;
            if (!rt.didScrub && std::abs(totalDx) >= 3.0f) {
                rt.didScrub = true;
                rt.scrubbing = true;
            }
            if (rt.didScrub) {
                const float deltaX = ptDip.x - rt.lastDragX;
                rt.lastDragX = ptDip.x;
                const float pxPerStep = (item.type == SettingType::Integer) ? 6.0f : 12.0f;
                rt.accumVal = std::clamp(rt.accumVal + (deltaX / pxPerStep) * item.step, item.minVal, item.maxVal);
                ApplyNumericValue(activeScrubIdx_, rt.accumVal);
                rt.gripSpring.AnimateTo(std::tanh(totalDx / 36.0) * 5.0);
            }
            return true;
        }

        if (pendingWindowDrag_) {
            if (std::hypot(ptDip.x - dragDownPt_.x, ptDip.y - dragDownPt_.y) >= 3.0f) {
                pendingWindowDrag_ = false;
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
        hoverSubIndex_ = -1;
        RequestRender();
        return true;
    }

    if (msg == WM_CAPTURECHANGED) {
        pendingWindowDrag_ = false;
        draggingScrollThumb_ = false;
        if (activeScrubIdx_ >= 0) {
            auto& rt = runtimes_[activeScrubIdx_];
            rt.scrubbing = false;
            rt.didScrub = false;
            rt.gripSpring.AnimateTo(0.0);
            activeScrubIdx_ = -1;
        }
        pressedId_ = ControlId::None;
        pressedIndex_ = -1;
        RequestRender();
        return true;
    }

    if (msg == WM_LBUTTONDOWN) {
        const HitZone* zone = HitTest(ptDip);
        if (menuOpen_ && (!zone || (zone->id != ControlId::MenuItem && zone->id != ControlId::MenuFab))) {
            SetMenuOpen(false);
        }
        if (openDropdownIdx_ >= 0 && (!zone || (zone->id != ControlId::SelectOptionItem && zone->id != ControlId::SelectTrigger))) {
            CloseDropdown();
        }
        if (openSectionIdx_ >= 0 && (!zone || (zone->id != ControlId::SectionMenuItem && zone->id != ControlId::SectionHeader))) {
            CloseSectionMenu();
        }
        if (!zone) {
            BlurAllNumberEdits(true);
            return false;
        }
        if (zone->id != ControlId::NumInput) {
            BlurAllNumberEdits(true);
        }

        if (zone->id == ControlId::ScrollThumb) {
            draggingScrollThumb_ = true;
            scrollDragStartY_ = ptDip.y;
            scrollDragStartOffset_ = scrollY_;
            return true;
        }
        if (zone->id == ControlId::NumGrip && zone->index >= 0) {
            activeScrubIdx_ = zone->index;
            auto& rt = runtimes_[activeScrubIdx_];
            const auto& item = items_[activeScrubIdx_];
            rt.dragStartX = ptDip.x;
            rt.lastDragX = ptDip.x;
            rt.accumVal = (item.type == SettingType::Integer) ? static_cast<float>(item.intVal) : item.floatVal;
            rt.didScrub = false;
            rt.scrubbing = false;
            return true;
        }
        if (zone->id == ControlId::NumInput && zone->index >= 0) {
            BeginNumberEdit(zone->index);
            return true;
        }
        if (zone->id == ControlId::HeaderDrag) {
            pendingWindowDrag_ = true;
            dragDownPt_ = ptDip;
            return true;
        }

        pressedId_ = zone->id;
        pressedIndex_ = zone->index;
        RequestRender();
        return true;
    }

    if (msg == WM_LBUTTONUP) {
        pendingWindowDrag_ = false;
        draggingScrollThumb_ = false;

        if (activeScrubIdx_ >= 0) {
            auto& rt = runtimes_[activeScrubIdx_];
            rt.scrubbing = false;
            rt.didScrub = false;
            rt.gripSpring.AnimateTo(0.0);
            activeScrubIdx_ = -1;
            RequestRender();
            return true;
        }

        const ControlId clicked = pressedId_;
        const int clickedIdx = pressedIndex_;
        pressedId_ = ControlId::None;
        pressedIndex_ = -1;

        const HitZone* zone = HitTest(ptDip);
        if (zone && zone->id == clicked && zone->index == clickedIdx) {
            const auto& str = GetConfigStrings(locale_);
            switch (clicked) {
            case ControlId::CloseBtn:
                if (callbacks_.onClose) callbacks_.onClose();
                break;
            case ControlId::SectionHeader:
                OpenSectionMenu(clickedIdx);
                break;
            case ControlId::SectionMenuItem:
                CloseSectionMenu();
                ScrollToSection(clickedIdx);
                break;
            case ControlId::BoolSwitch:
                if (clickedIdx >= 0 && clickedIdx < static_cast<int>(items_.size())) {
                    OnBoolToggled(clickedIdx, !items_[clickedIdx].boolVal);
                }
                break;
            case ControlId::SelectTrigger:
                OpenDropdown(clickedIdx);
                break;
            case ControlId::SelectOptionItem:
                if (zone->index >= 0 && zone->index < static_cast<int>(items_.size()) &&
                    zone->subIndex >= 0 && zone->subIndex < static_cast<int>(items_[zone->index].options.size())) {
                    OnSelectChosen(zone->index, items_[zone->index].options[zone->subIndex].value);
                }
                break;
            case ControlId::SaveBtn:
                BlurAllNumberEdits(true);
                if (callbacks_.onSave) callbacks_.onSave(items_);
                ShowModal(str.savedTitle, str.savedMessage);
                break;
            case ControlId::MenuFab:
                SetMenuOpen(!menuOpen_);
                break;
            case ControlId::MenuItem:
                SetMenuOpen(false);
                switch (clickedIdx) {
                case 0:
                    SetLightMode(!lightMode_);
                    break;
                case 1:
                    SetLocale(locale_ == Locale::Zh ? Locale::En : Locale::Zh);
                    break;
                case 2:
                    if (callbacks_.onRefresh) {
                        callbacks_.onRefresh();
                    }
                    break;
                case 3:
                    if (callbacks_.onReset) {
                        callbacks_.onReset();
                    }
                    break;
                case 4:
                    ShowModal(str.aboutTitle, str.aboutText);
                    break;
                default:
                    break;
                }
                break;
            case ControlId::ModalCloseBtn:
            case ControlId::ModalBackdrop:
                CloseModal();
                break;
            default:
                break;
            }
        }
        RequestRender();
        return true;
    }

    if (msg == WM_MOUSEWHEEL) {
        if (modal_.visible) return true;
        const short deltaZ = GET_WHEEL_DELTA_WPARAM(wParam);
        const float dir = (deltaZ > 0) ? 1.0f : -1.0f;
        const HitZone* zone = HitTest(ptDip);
        if (zone && (zone->id == ControlId::NumGrip || zone->id == ControlId::NumInput) &&
            zone->index >= 0 && zone->index < static_cast<int>(items_.size())) {
            const auto& item = items_[zone->index];
            const float cur = (item.type == SettingType::Integer) ? static_cast<float>(item.intVal) : item.floatVal;
            ApplyNumericValue(zone->index, cur + dir * item.step);
            return true;
        }
        if (D2dUI::ContainsPt(scrollViewportRect_, ptDip)) {
            ScrollBy(-dir * kScrollWheelStep);
            return true;
        }
        return false;
    }

    if (msg == WM_KEYDOWN) {
        if (EditingItemIndex() >= 0) {
            return HandleNumberKeyDown(wParam);
        }
        if (wParam == VK_ESCAPE) {
            if (modal_.visible) {
                CloseModal();
                return true;
            }
            if (menuOpen_) {
                SetMenuOpen(false);
                return true;
            }
            if (openDropdownIdx_ >= 0) {
                CloseDropdown();
                return true;
            }
            if (openSectionIdx_ >= 0) {
                CloseSectionMenu();
                return true;
            }
            if (callbacks_.onClose) callbacks_.onClose();
            return true;
        }
        return false;
    }

    if (msg == WM_CHAR) {
        if (EditingItemIndex() >= 0) {
            return HandleNumberChar(static_cast<wchar_t>(wParam));
        }
        return false;
    }

    (void)lParam;
    return false;
}

void ConfigView::CollectHitRects(std::vector<D2D1_RECT_F>& outHitRects) const {
    outHitRects.clear();
    outHitRects.push_back(headerRect_);
    outHitRects.push_back(bodyCardRect_);
    outHitRects.push_back(saveBtnRect_);
    outHitRects.push_back(closeBtnRect_);
}

void ConfigView::OnWindowDeactivated() {
    hoverId_ = ControlId::None;
    hoverIndex_ = -1;
    hoverSubIndex_ = -1;
    pressedId_ = ControlId::None;
    pressedIndex_ = -1;
    draggingScrollThumb_ = false;
    pendingWindowDrag_ = false;
    if (activeScrubIdx_ >= 0) {
        auto& rt = runtimes_[activeScrubIdx_];
        rt.scrubbing = false;
        rt.didScrub = false;
        rt.gripSpring.AnimateTo(0.0);
        activeScrubIdx_ = -1;
    }
    BlurAllNumberEdits(true);
    CloseDropdown();
    CloseSectionMenu();
    scrollAnimActive_ = false;
    SetMenuOpen(false);
    RequestRender();
}

void ConfigView::RequestRender() const {
    if (requestRender_) requestRender_();
}

void ConfigView::NotifyLayoutChanged() const {
    if (onLayoutChanged_) onLayoutChanged_();
}

} // namespace ConfigUI
