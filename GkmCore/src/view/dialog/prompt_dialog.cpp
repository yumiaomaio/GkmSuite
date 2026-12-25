#include "prompt_dialog.hpp"
#include "dcomp_overlay.hpp"
#include "utils.hpp"
#include "view/common/utils.hpp"

#include <d2d1helper.h>
#include <windowsx.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <numbers>
#include <vector>

namespace
{
using D2dDialogUtils::Color;
using D2dDialogUtils::Contains;

// -------------------- Size Constants --------------------
constexpr float kHeaderHeight = 86.0f;
constexpr float kHeaderBodyGap = 10.0f;
constexpr float kBodyMin = 260.0f;
constexpr float kBodyMax = 560.0f;           // ~10 lines before scrolling
constexpr float kBtnGap = 36.0f;
constexpr float kBorderWidth = 5.0f;         // button gradient border width
constexpr float kContentPadX = 50.0f;
constexpr float kContentPadTop = 50.0f;
constexpr float kContentPadBottom = 20.0f;
constexpr float kWarnGap = 14.0f;
constexpr float kMinAutoScale = 0.35f;       // allow narrow high-DPI portrait windows to fit cleanly
constexpr float kAnimSeconds = 0.2f;         // matches Vue transition 0.2s ease
constexpr float kSparkRSize = 54.0f;

constexpr float kNotchRadius = 18.0f;        // mask circle 15px
constexpr float kTitlePadLeft = 58.0f;
constexpr float kTitlePadRight = 120.0f;     // room for the right star
constexpr float kScrollbarWidth = 8.0f;
constexpr float kScrollbarInsetRight = 10.0f;
constexpr float kScrollbarInsetTop = 14.0f;
constexpr float kScrollbarInsetBottom = 8.0f;

constexpr float kBtnWidthConfirm = 330.0f;
constexpr float kBtnWidthSingle = 270.0f;
constexpr float kBtnHeightConfirm = 110.0f;
constexpr float kBtnHeightSingle = 90.0f;
constexpr float kCornerTop = 6.0f;
constexpr float kCornerBottomRight = 6.0f;
constexpr float kCornerBottomLeft = 48.0f;
constexpr float kPillRadius = 0.0f;          // slot-end radius: 0 = follow slot height; >0 = fixed
constexpr float kSparkLSize = 28.0f;         // header left star size (right star fixed at 54)

constexpr float kShadowAlphas[4] = {0.12f, 0.08f, 0.05f, 0.02f};

float EaseOutQuad(float t)
{
    return 1.0f - (1.0f - t) * (1.0f - t);
}

ComPtr<IDWriteTextFormat> CreateTextFormat(
    IDWriteFactory* dw, float size, DWRITE_FONT_WEIGHT weight, bool emergencyBreak = false)
{
    static const wchar_t* kFonts[] = {L"Microsoft YaHei UI", L"Microsoft YaHei",
                                      L"Yu Gothic UI", L"Meiryo", L"Segoe UI"};
    for (const auto* font : kFonts)
    {
        ComPtr<IDWriteTextFormat> fmt;
        if (SUCCEEDED(dw->CreateTextFormat(
                font, nullptr, weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                size, L"ja-jp", fmt.GetAddressOf())))
        {
            if (emergencyBreak)
                fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_EMERGENCY_BREAK);
            return fmt;
        }
    }
    return nullptr;
}

bool CreateTextLayout(IDWriteFactory* dw, IDWriteTextFormat* fmt, const std::wstring& text,
                      float maxWidth, float maxHeight, ComPtr<IDWriteTextLayout>& out)
{
    out.Reset();
    if (text.empty())
        return false;
    return SUCCEEDED(dw->CreateTextLayout(
        text.c_str(), static_cast<UINT32>(text.size()), fmt,
        maxWidth, maxHeight, out.GetAddressOf()));
}

struct SlotGeometry
{
    D2D1_RECT_F rect;
    float radius;
};

void AddStarFigure(ID2D1GeometrySink* sink, D2D1_POINT_2F center, float outerR, float innerR)
{
    constexpr int kPoints = 8;
    sink->BeginFigure(D2D1::Point2F(center.x, center.y - outerR), D2D1_FIGURE_BEGIN_FILLED);
    for (int i = 1; i < kPoints; ++i)
    {
        const float angle = (static_cast<float>(i) * 45.0f - 90.0f) * std::numbers::pi_v<float> / 180.0f;
        const float r = (i % 2 == 0) ? outerR : innerR;
        sink->AddLine(D2D1::Point2F(
            center.x + r * std::cos(angle),
            center.y + r * std::sin(angle)));
    }
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
}
}

// ==================== Construction / Show / Hide ====================

PromptDialog::PromptDialog(HWND hostWindow)
{
    overlay_ = std::make_unique<DCompOverlay>();
    if (!overlay_->Create(hostWindow, L"PromptDialogWnd", L"PromptDialog"))
    {
        overlay_.reset();
        return;
    }

    d2d_ = overlay_->Factory();
    dwrite_ = overlay_->DWrite();

    fmtTitle_ = CreateTextFormat(dwrite_.Get(), 34.0f, DWRITE_FONT_WEIGHT_BOLD);
    fmtMsg_ = CreateTextFormat(dwrite_.Get(), 30.0f, DWRITE_FONT_WEIGHT_NORMAL, true);
    fmtWarn_ = CreateTextFormat(dwrite_.Get(), 30.0f, DWRITE_FONT_WEIGHT_NORMAL, true);
    fmtBtn_ = CreateTextFormat(dwrite_.Get(), 31.0f, DWRITE_FONT_WEIGHT_BOLD);

    d2d_->CreateStrokeStyle(
        D2D1::StrokeStyleProperties(
            D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
            D2D1_LINE_JOIN_ROUND, 10.0f, D2D1_DASH_STYLE_SOLID, 0.0f),
        nullptr, 0, &roundStroke_);

    overlay_->SetRenderCallback([this](ID2D1DeviceContext* dc, D2D1_SIZE_F size) {
        return Draw(dc, size);
    });
    overlay_->SetInputCallback([this](HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        return HandleInput(hwnd, msg, wParam, lParam);
    });
    overlay_->SetDeactivatedCallback([this] { ResetInteraction(); });
    overlay_->SetCloseCallback([this] {
        const uint64_t gen = showGeneration_;
        if (events.onClose)
            events.onClose();
        if (gen == showGeneration_)
            Hide();
    });
}

PromptDialog::~PromptDialog() = default;

void PromptDialog::Show(const PromptDialogProps& p)
{
    ++showGeneration_;
    props = p;
    scrollOffset_ = 0.0f;
    pressed_ = PressedButton::None;
    hoverArea_ = DialogHitArea::None;
    draggingScroll_ = false;
    draggingThumb_ = false;
    trackingMouse_ = false;
    layoutDirty_ = true;

    if (!overlay_)
    {
        state_ = DialogAnimState::Hidden;
        return;
    }

    state_ = DialogAnimState::Showing;
    animStart_ = std::chrono::steady_clock::now();
    overlay_->Show();
    if (!overlay_->IsVisible())
        state_ = DialogAnimState::Hidden;
}

void PromptDialog::SetCustomContent(std::shared_ptr<IDialogContent> content)
{
    customContent_ = std::move(content);
    layoutDirty_ = true;
    if (overlay_)
        overlay_->RequestRender();
}

void PromptDialog::SetScaleOverride(std::optional<float> scale)
{
    scaleOverride_ = scale;
    layoutDirty_ = true;
    if (overlay_)
        overlay_->RequestRender();
}

void PromptDialog::Hide()
{
    if (state_ == DialogAnimState::Hidden || state_ == DialogAnimState::Hiding)
        return;
    pressed_ = PressedButton::None;
    draggingScroll_ = false;
    draggingThumb_ = false;
    hoverArea_ = DialogHitArea::None;

    if (!overlay_ || !overlay_->IsVisible())
    {
        state_ = DialogAnimState::Hidden;
        return;
    }

    state_ = DialogAnimState::Hiding;
    animStart_ = std::chrono::steady_clock::now();
    overlay_->RequestRender();
}

void PromptDialog::SyncAnchor()
{
    if (overlay_)
        overlay_->SyncAnchor();
}

// ==================== Sizes ====================

float PromptDialog::EffWidth(const PromptDialogProps& p)
{
    if (p.width.has_value())
        return *p.width;
    return p.variant == DialogVariant::Single ? 820.0f : 970.0f;
}

float PromptDialog::EffBtnWidth(const PromptDialogProps& p)
{
    return p.variant == DialogVariant::Single ? kBtnWidthSingle : kBtnWidthConfirm;
}

float PromptDialog::EffBtnHeight(const PromptDialogProps& p)
{
    return p.variant == DialogVariant::Single ? kBtnHeightSingle : kBtnHeightConfirm;
}

float PromptDialog::ComputeDialogWidth(const PromptDialogProps& p, D2D1_SIZE_F area) const
{
    return std::min(EffWidth(p) * scale_, std::max(0.0f, area.width - 40.0f));
}

float PromptDialog::MeasureContentHeight(float contentWidth) const
{
    const float verticalPad = (kContentPadTop + kContentPadBottom) * scale_;
    if (customContent_)
    {
        return customContent_->MeasureHeight(dwrite_.Get(), contentWidth) + verticalPad;
    }

    float h = kContentPadTop * scale_ + msgH_;
    if (warnLayout_)
    {
        if (msgLayout_)
            h += kWarnGap * scale_;
        h += warnH_;
    }
    return h + kContentPadBottom * scale_;
}

PromptDialogLayout PromptDialog::ComputeLayout(const PromptDialogProps& p, D2D1_SIZE_F area,
                                             float contentHeight) const
{
    PromptDialogLayout layout;

    const bool isSingle = (p.variant == DialogVariant::Single);
    const float s = scale_;

    const float width = ComputeDialogWidth(p, area);
    const float btnHeight = EffBtnHeight(p) * s;
    const float btnGap = kBtnGap * s;
    const float sideMargin = 16.0f * s;
    const float maxBtnWidth = isSingle
        ? std::max(1.0f, width - 2.0f * sideMargin)
        : std::max(1.0f, (width - 2.0f * sideMargin - btnGap) * 0.5f);
    const float btnWidth = std::min(EffBtnWidth(p) * s, maxBtnWidth);

    const float overhang = btnHeight / 2.0f;
    const float pillH = overhang + 10.0f * s;
    const float bottomReserve = pillH + 10.0f * s;
    // Include the bottom button-slot cutout reserve so short/medium content expands without scrolling,
    // and cap against available viewport height so buttons stay reachable on short windows.
    const float maxAvailBody = std::max(
        bottomReserve + 40.0f * s,
        area.height - 80.0f * s - (kHeaderHeight + kHeaderBodyGap) * s - overhang);
    const float minBody = std::min(kBodyMin * s, maxAvailBody);
    const float maxBody = std::min(kBodyMax * s, maxAvailBody);
    const float bodyHeight = std::clamp(contentHeight + bottomReserve, minBody, maxBody);

    const float totalHeight = (kHeaderHeight + kHeaderBodyGap) * s + bodyHeight + overhang;
    const float left = std::max(20.0f * s, (area.width - width) * 0.5f);
    const float top = std::max(40.0f * s, (area.height - totalHeight) * 0.5f);

    layout.width = width;
    layout.btnWidth = btnWidth;
    layout.btnHeight = btnHeight;
    layout.overhang = overhang;
    layout.pillH = pillH;
    layout.bodyHeight = bodyHeight;
    layout.scale = s;

    layout.dialog = D2D1::RectF(left, top, left + width, top + totalHeight);
    layout.header = D2D1::RectF(left, top, left + width, top + kHeaderHeight * s);
    layout.body = D2D1::RectF(left, top + (kHeaderHeight + kHeaderBodyGap) * s,
                              left + width,
                              top + (kHeaderHeight + kHeaderBodyGap) * s + bodyHeight);

    // Reserve pillH + 10 at the bottom so scrolled content never enters the button slot cutout.
    layout.scrollViewport = D2D1::RectF(layout.body.left, layout.body.top,
                                        layout.body.right,
                                        layout.body.bottom - bottomReserve);

    const float buttonTop = layout.body.bottom - overhang;
    const float buttonBottom = buttonTop + btnHeight;

    if (isSingle)
    {
        const float x = left + (width - btnWidth) * 0.5f;
        layout.single.rect = D2D1::RectF(x, buttonTop, x + btnWidth, buttonBottom);
        layout.single.visible = true;
    }
    else
    {
        const float totalBtns = btnWidth * 2.0f + kBtnGap * s;
        const float offset = left + (width - totalBtns) * 0.5f;
        layout.cancel.rect = D2D1::RectF(offset, buttonTop, offset + btnWidth, buttonBottom);
        layout.cancel.visible = true;
        layout.ok.rect = D2D1::RectF(offset + btnWidth + kBtnGap * s, buttonTop,
                                     offset + btnWidth + kBtnGap * s + btnWidth, buttonBottom);
        layout.ok.visible = true;
    }

    return layout;
}

// ==================== Layout / Resource Updates ====================

void PromptDialog::UpdateLayout(ID2D1DeviceContext* rt, D2D1_SIZE_F target)
{
    const D2D1_SIZE_F area = target;
    lastTargetSize_ = target;

    // Auto scale uses 1080p height baseline, constrained by confirm width (970) so variants share font sizes.
    if (scaleOverride_.has_value())
        scale_ = std::clamp(*scaleOverride_, 0.25f, 4.0f);
    else
        scale_ = std::clamp(
            std::min(area.height / 1080.0f, (area.width - 40.0f) / 970.0f),
            kMinAutoScale, 2.0f);
    if (scale_ != lastFontScale_)
    {
        lastFontScale_ = scale_;
        // IDWriteTextFormat is immutable after creation; rebuild when scale changes.
        fmtTitle_ = CreateTextFormat(dwrite_.Get(), 34.0f * scale_, DWRITE_FONT_WEIGHT_BOLD);
        fmtMsg_ = CreateTextFormat(dwrite_.Get(), 30.0f * scale_, DWRITE_FONT_WEIGHT_NORMAL, true);
        fmtWarn_ = CreateTextFormat(dwrite_.Get(), 30.0f * scale_, DWRITE_FONT_WEIGHT_NORMAL, true);
        fmtBtn_ = CreateTextFormat(dwrite_.Get(), 31.0f * scale_, DWRITE_FONT_WEIGHT_BOLD);
        if (fmtBtn_)
        {
            fmtBtn_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            ComPtr<IDWriteInlineObject> ellipsis;
            if (SUCCEEDED(dwrite_->CreateEllipsisTrimmingSign(fmtBtn_.Get(), &ellipsis)))
            {
                DWRITE_TRIMMING trim{};
                trim.granularity = DWRITE_TRIMMING_GRANULARITY_CHARACTER;
                fmtBtn_->SetTrimming(&trim, ellipsis.Get());
            }
        }
    }

    const float dialogWidth = ComputeDialogWidth(props, area);
    const float textWidth = std::max(1.0f, dialogWidth - 2.0f * kContentPadX * scale_);
    if (customContent_)
    {
        msgLayout_.Reset();
        warnLayout_.Reset();
        msgH_ = warnH_ = 0.0f;
    }
    else
    {
        CreateTextLayout(dwrite_.Get(), fmtMsg_.Get(), props.message, textWidth, 4096.0f, msgLayout_);
        if (msgLayout_)
        {
            DWRITE_TEXT_METRICS m{};
            msgLayout_->GetMetrics(&m);
            msgH_ = m.height;
        }
        else
        {
            msgH_ = 0.0f;
        }

        if (!props.warning.empty())
        {
            CreateTextLayout(dwrite_.Get(), fmtWarn_.Get(), props.warning, textWidth, 4096.0f, warnLayout_);
            DWRITE_TEXT_METRICS m{};
            warnLayout_->GetMetrics(&m);
            warnH_ = m.height;
        }
        else
        {
            warnLayout_.Reset();
            warnH_ = 0.0f;
        }
    }

    const float contentHeight = MeasureContentHeight(textWidth);
    layout_ = ComputeLayout(props, area, contentHeight);

    CreateTextLayout(dwrite_.Get(), fmtTitle_.Get(), props.title,
                     std::max(1.0f, layout_.width - (kTitlePadLeft + kTitlePadRight) * scale_),
                     kHeaderHeight * scale_, titleLayout_);
    if (titleLayout_)
    {
        titleLayout_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }
    const float cancelMaxW = std::max(1.0f, layout_.btnWidth - (32.0f + 22.0f + 28.0f) * scale_);
    const float okMaxW = (props.variant == DialogVariant::Single)
        ? std::max(1.0f, layout_.btnWidth - 28.0f * scale_)
        : std::max(1.0f, layout_.btnWidth - (44.0f + 22.0f + 28.0f) * scale_);
    CreateTextLayout(dwrite_.Get(), fmtBtn_.Get(), props.cancelText, cancelMaxW, layout_.btnHeight, cancelTextLayout_);
    CreateTextLayout(dwrite_.Get(), fmtBtn_.Get(), props.okText, okMaxW, layout_.btnHeight, okTextLayout_);

    const float viewportH = layout_.scrollViewport.bottom - layout_.scrollViewport.top;
    maxScroll_ = std::max(0.0f, contentHeight - viewportH);
    scrollOffset_ = std::clamp(scrollOffset_, 0.0f, maxScroll_);

    BuildGeometries();
    EnsureBrushes(rt);

    layoutDirty_ = false;
}

void PromptDialog::EnsureBrushes(ID2D1DeviceContext* rt)
{
    if (!rt)
        return;

    auto solid = [&](D2D1_COLOR_F c, ComPtr<ID2D1SolidColorBrush>& out)
    {
        out.Reset();
        rt->CreateSolidColorBrush(c, &out);
    };

    solid(Color(0x1E2023, 0.42f), overlayBrush_);
    solid(Color(0xF6F6F8), bodyBrush_);
    solid(Color(0xFFFFFF, 0.42f), shineBrush_);
    solid(Color(0xFFFFFF), titleBrush_);
    solid(Color(0x3D3D3D), msgBrush_);
    solid(Color(0xE4686A), warnBrush_);
    solid(Color(0xF7941D), sparkLBrush_);
    solid(Color(0xF5B32B), sparkRBrush_);
    solid(Color(0x383838), btnCancelTextBrush_);
    solid(Color(0xFFFFFF), btnOkTextBrush_);
    solid(Color(0x454545), iconCancelBrush_);
    solid(Color(0xFFFFFF), iconOkBrush_);
    for (int i = 0; i < 4; ++i)
    {
        shadowLayers_[i].Reset();
        rt->CreateSolidColorBrush(Color(0x676767, kShadowAlphas[i]), &shadowLayers_[i]);
    }
    solid(Color(0x787878, 0.35f), scrollThumbBrush_);
    solid(Color(0xFFFFFF, 0.05f), hoverWashBrush_);

    layer_.Reset();
    rt->CreateLayer(&layer_);

    headerGrad_ = D2dDialogUtils::CreateLinearGradient(rt,
        D2D1::Point2F(layout_.header.left, layout_.header.top),
        D2D1::Point2F(layout_.header.right, layout_.header.top),
        {{0.00f, Color(0xF7951D)}, {0.75f, Color(0xF9A834)}, {1.00f, Color(0xF9AE3C)}});
}

void PromptDialog::BuildGeometries()
{
    auto* f = d2d_.Get();

    std::vector<SlotGeometry> slots;
    {
        const float bw = layout_.btnWidth;
        const float bh = layout_.btnHeight;
        const float pillH = layout_.pillH;

        const float straightW = std::max(0.0f, bw - bh);
        const float halfStraight = straightW * 0.5f;

        const float defaultPr = pillH;
        const float pr = std::max(kPillRadius > 0.0f ? kPillRadius : defaultPr, pillH * 0.5f);

        const float slotTop = layout_.body.bottom - pillH;
        const float halfWidth = halfStraight + pr;

        auto makeSlot = [&](float cxLocal)
        {
            const float cx = layout_.body.left + cxLocal;
            SlotGeometry s{};
            s.rect = D2D1::RectF(cx - halfWidth, slotTop, cx + halfWidth, slotTop + 2.0f * pr);
            s.radius = pr;
            slots.push_back(s);
        };

        if (props.variant == DialogVariant::Single)
        {
            makeSlot(layout_.width / 2.0f);
        }
        else
        {
            // Slot centers must match the scaled button gap so cutouts align with buttons.
            const float total = bw * 2.0f + kBtnGap * layout_.scale;
            const float offset = (layout_.width - total) * 0.5f;
            makeSlot(offset + bw * 0.5f);
            makeSlot(offset + bw + kBtnGap * layout_.scale + bw * 0.5f);
        }
    }

    f->CreatePathGeometry(&panelPath_);
    {
        ComPtr<ID2D1GeometrySink> sink;
        panelPath_->Open(&sink);
        sink->SetFillMode(D2D1_FILL_MODE_ALTERNATE);
        D2dUI::AddRoundedRectFigure(sink.Get(), layout_.body,
            kCornerTop * layout_.scale, kCornerTop * layout_.scale,
            kCornerBottomRight * layout_.scale, kCornerBottomLeft * layout_.scale);
        for (const auto& slot : slots)
        {
            D2dUI::AddRoundedRectFigure(sink.Get(), slot.rect,
                slot.radius, slot.radius, slot.radius, slot.radius);
        }
        sink->Close();
    }

    f->CreatePathGeometry(&headerPath_);
    {
        ComPtr<ID2D1GeometrySink> sink;
        headerPath_->Open(&sink);
        sink->SetFillMode(D2D1_FILL_MODE_ALTERNATE);
        D2dUI::AddRoundedRectFigure(sink.Get(), layout_.header,
            10.0f * layout_.scale, 42.0f * layout_.scale,
            6.0f * layout_.scale, 6.0f * layout_.scale);

        const float cx = layout_.header.left;
        const float cy = (layout_.header.top + layout_.header.bottom) * 0.5f;
        sink->BeginFigure(D2D1::Point2F(cx + kNotchRadius * layout_.scale, cy),
                          D2D1_FIGURE_BEGIN_FILLED);
        sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(cx - kNotchRadius * layout_.scale, cy),
            D2D1::SizeF(kNotchRadius * layout_.scale, kNotchRadius * layout_.scale), 0.0f,
            D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
        sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(cx + kNotchRadius * layout_.scale, cy),
            D2D1::SizeF(kNotchRadius * layout_.scale, kNotchRadius * layout_.scale), 0.0f,
            D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        sink->Close();
    }

    f->CreatePathGeometry(&shinePath_);
    {
        ComPtr<ID2D1GeometrySink> sink;
        shinePath_->Open(&sink);
        const float w = layout_.width * 0.27f;
        const float x0 = layout_.header.right - w;
        const float top = layout_.header.top;
        const float bot = layout_.header.bottom;
        sink->BeginFigure(D2D1::Point2F(x0 + 0.38f * w, top), D2D1_FIGURE_BEGIN_FILLED);
        sink->AddLine(D2D1::Point2F(x0 + w, top));
        sink->AddLine(D2D1::Point2F(x0 + w, bot));
        sink->AddLine(D2D1::Point2F(x0, bot));
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        sink->Close();
    }

    {
        const float s = (kSparkLSize * layout_.scale) / 26.0f;
        const D2D1_POINT_2F center = {
            layout_.dialog.left - 11.0f * layout_.scale + kSparkLSize * layout_.scale * 0.5f,
            layout_.dialog.top + 43.0f * layout_.scale};
        f->CreatePathGeometry(&sparkLPath_);
        ComPtr<ID2D1GeometrySink> sink;
        sparkLPath_->Open(&sink);
        AddStarFigure(sink.Get(), center, 12.0f * s, 3.677f * s);
        sink->Close();
    }

    {
        const D2D1_POINT_2F center = {
            layout_.header.right - 24.0f * layout_.scale - kSparkRSize * layout_.scale * 0.5f,
            layout_.dialog.top + 43.0f * layout_.scale};
        f->CreatePathGeometry(&sparkRPath_);
        ComPtr<ID2D1GeometrySink> sink;
        sparkRPath_->Open(&sink);
        AddStarFigure(sink.Get(), center, 14.0f * layout_.scale, 4.808f * layout_.scale);
        sink->Close();
    }
}

// ==================== Rendering ====================

bool PromptDialog::Draw(ID2D1DeviceContext* rt, D2D1_SIZE_F target)
{
    if (!overlay_)
        return false;

    if (state_ == DialogAnimState::Hidden)
    {
        overlay_->Hide();
        return false;
    }

    if (rt != lastRt_)
    {
        lastRt_ = rt;
        d2d_ = overlay_->Factory();
        dwrite_ = overlay_->DWrite();
        layoutDirty_ = true;
    }
    if (overlay_->DpiScale() != lastDpiScale_)
    {
        lastDpiScale_ = overlay_->DpiScale();
        layoutDirty_ = true;
    }

    if (layoutDirty_ ||
        target.width != lastTargetSize_.width || target.height != lastTargetSize_.height)
    {
        UpdateLayout(rt, target);
    }

    float t = 0.0f;
    if (state_ == DialogAnimState::Showing || state_ == DialogAnimState::Hiding)
    {
        const auto now = std::chrono::steady_clock::now();
        t = std::clamp(std::chrono::duration<float>(now - animStart_).count() / kAnimSeconds,
                       0.0f, 1.0f);
    }

    if (state_ == DialogAnimState::Showing)
    {
        if (t >= 1.0f)
        {
            state_ = DialogAnimState::Shown;
            t = 1.0f;
        }
    }
    else if (state_ == DialogAnimState::Hiding)
    {
        if (t >= 1.0f)
        {
            state_ = DialogAnimState::Hidden;
            overlay_->Hide();
            return false;
        }
    }

    float progress = 1.0f;
    if (state_ == DialogAnimState::Showing)
        progress = EaseOutQuad(t);
    else if (state_ == DialogAnimState::Hiding)
        progress = 1.0f - EaseOutQuad(t);

    // Base transform maps DIPs to physical pixels (DC operates at 96 DPI).
    D2D1_MATRIX_3X2_F base = D2D1::Matrix3x2F::Scale(overlay_->DpiScale(), overlay_->DpiScale());
    rt->SetTransform(base);

    ComPtr<ID2D1SolidColorBrush> overlay = overlayBrush_;
    if (progress < 1.0f)
        rt->CreateSolidColorBrush(Color(0x1E2023, 0.42f * progress), &overlay);
    rt->FillRectangle(D2D1::RectF(0, 0, target.width, target.height), overlay.Get());

    if (progress <= 0.0f)
    {
        rt->SetTransform(D2D1::Matrix3x2F::Identity());
        return true;
    }

    D2D1_LAYER_PARAMETERS layer = D2D1::LayerParameters();
    layer.opacity = progress;
    rt->PushLayer(&layer, nullptr);

    const float scale = 0.96f + 0.04f * progress;
    const float dy = 8.0f * layout_.scale * (1.0f - progress);
    const D2D1_POINT_2F center = {
        (layout_.dialog.left + layout_.dialog.right) * 0.5f,
        (layout_.dialog.top + layout_.dialog.bottom) * 0.5f};

    D2D1_MATRIX_3X2_F old;
    rt->GetTransform(&old);
    // D2D uses row-vector multiplication: apply DIP-space animation before the DPI base transform.
    rt->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale, center) *
                     D2D1::Matrix3x2F::Translation(0.0f, dy) * old);

    DrawHeader(rt);
    DrawBody(rt);
    DrawScrollContent(rt);
    DrawButtons(rt);

    rt->SetTransform(old);
    rt->PopLayer();
    rt->SetTransform(D2D1::Matrix3x2F::Identity());

    return state_ == DialogAnimState::Showing || state_ == DialogAnimState::Hiding;
}

// ==================== Input ====================

bool PromptDialog::HandleInput(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (!overlay_)
        return false;

    const float s = overlay_->DpiScale();
    const auto toDip = [s](LPARAM lp) {
        return D2D1::Point2F(GET_X_LPARAM(lp) / s, GET_Y_LPARAM(lp) / s);
    };

    switch (msg)
    {
    case WM_LBUTTONDOWN:
    {
        const bool handled = OnLButtonDown(toDip(lParam));
        if (handled && (pressed_ != PressedButton::None || draggingScroll_))
            SetCapture(hwnd);
        overlay_->RequestRender();
        return handled;
    }
    case WM_LBUTTONUP:
    {
        const bool handled = OnLButtonUp(toDip(lParam));
        if (GetCapture() == hwnd)
            ReleaseCapture();
        overlay_->RequestRender();
        return handled;
    }
    case WM_CAPTURECHANGED:
    {
        if (reinterpret_cast<HWND>(lParam) != hwnd)
        {
            pressed_ = PressedButton::None;
            draggingScroll_ = false;
            overlay_->RequestRender();
        }
        return true;
    }
    case WM_MOUSEMOVE:
    {
        if (!trackingMouse_)
        {
            TRACKMOUSEEVENT tme{sizeof(TRACKMOUSEEVENT), TME_LEAVE, hwnd, 0};
            if (TrackMouseEvent(&tme))
                trackingMouse_ = true;
        }
        const DialogHitArea prevHover = hoverArea_;
        OnMouseMove(toDip(lParam));
        if (draggingScroll_ || hoverArea_ != prevHover)
            overlay_->RequestRender();
        return true;
    }
    case WM_MOUSELEAVE:
    {
        trackingMouse_ = false;
        const DialogHitArea prevHover = hoverArea_;
        OnMouseLeave();
        if (prevHover != DialogHitArea::None)
            overlay_->RequestRender();
        return true;
    }
    case WM_MOUSEWHEEL:
    {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        ScreenToClient(hwnd, &pt);
        const bool handled =
            OnMouseWheel(D2D1::Point2F(pt.x / s, pt.y / s), GET_WHEEL_DELTA_WPARAM(wParam));
        if (handled)
            overlay_->RequestRender();
        return handled;
    }
    default:
        return false;
    }
}

// ==================== Section Drawing ====================

void PromptDialog::DrawHeader(ID2D1DeviceContext* rt) const
{
    if (sparkLPath_)
        rt->FillGeometry(sparkLPath_.Get(), sparkLBrush_.Get());

    if (headerPath_)
    {
        // Clip to header box so the left notch circle doesn't reverse-fill outside.
        rt->PushAxisAlignedClip(&layout_.header, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        rt->FillGeometry(headerPath_.Get(), headerGrad_.Get());
        rt->PopAxisAlignedClip();
    }

    if (shinePath_)
    {
        // Clip slanted shine quad to header geometry mask.
        if (layer_)
        {
            D2D1_LAYER_PARAMETERS lp = D2D1::LayerParameters();
            lp.geometricMask = headerPath_.Get();
            lp.maskAntialiasMode = D2D1_ANTIALIAS_MODE_PER_PRIMITIVE;
            rt->PushLayer(&lp, layer_.Get());
            rt->FillGeometry(shinePath_.Get(), shineBrush_.Get());
            rt->PopLayer();
        }
        else
        {
            rt->FillGeometry(shinePath_.Get(), shineBrush_.Get());
        }
    }

    if (titleLayout_)
    {
        rt->DrawTextLayout(
            D2D1::Point2F(layout_.header.left + kTitlePadLeft * layout_.scale,
                          layout_.header.top),
            titleLayout_.Get(), titleBrush_.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }

    if (sparkRPath_)
        rt->FillGeometry(sparkRPath_.Get(), sparkRBrush_.Get());
    const D2D1_POINT_2F c = {
        layout_.header.right - 24.0f * layout_.scale - kSparkRSize * layout_.scale * 0.5f,
        layout_.dialog.top + 43.0f * layout_.scale};
    constexpr float kOuter = 18.0f, kInner = 12.5f;
    for (int k = 0; k < 4; ++k)
    {
        const float dx = (k < 2) ? 1.0f : -1.0f;
        const float dy = (k % 2 == 0) ? 1.0f : -1.0f;
        rt->DrawLine(
            D2D1::Point2F(c.x + dx * kOuter * layout_.scale, c.y + dy * kOuter * layout_.scale),
            D2D1::Point2F(c.x + dx * kInner * layout_.scale, c.y + dy * kInner * layout_.scale),
            sparkRBrush_.Get(), 4.0f * layout_.scale, roundStroke_.Get());
    }
}

void PromptDialog::DrawBody(ID2D1DeviceContext* rt) const
{
    if (!panelPath_)
        return;
    // Clip to body box so even-odd slot cutouts extending below don't reverse-fill.
    rt->PushAxisAlignedClip(&layout_.body, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    rt->FillGeometry(panelPath_.Get(), bodyBrush_.Get());
    rt->PopAxisAlignedClip();
}

PromptDialog::ScrollbarMetrics PromptDialog::ComputeScrollbarMetrics() const
{
    ScrollbarMetrics sb{};
    const D2D1_RECT_F& viewport = layout_.scrollViewport;
    const float viewportH = std::max(0.0f, viewport.bottom - viewport.top);
    if (viewportH <= 0.0f || maxScroll_ <= 0.0f)
        return sb;

    const float contentH = viewportH + maxScroll_;
    sb.trackTop = viewport.top + kScrollbarInsetTop * layout_.scale;
    const float trackBottom = std::max(sb.trackTop, viewport.bottom - kScrollbarInsetBottom * layout_.scale);
    sb.trackH = trackBottom - sb.trackTop;
    sb.thumbH = std::clamp(sb.trackH * (viewportH / contentH),
                           std::min(sb.trackH, 30.0f * layout_.scale), sb.trackH);
    sb.maxThumbTop = std::max(0.0f, sb.trackH - sb.thumbH);
    const float ratio = std::clamp(scrollOffset_ / maxScroll_, 0.0f, 1.0f);
    sb.thumbTop = sb.trackTop + ratio * sb.maxThumbTop;

    const float thumbRight = viewport.right - kScrollbarInsetRight * layout_.scale;
    const float thumbLeft = thumbRight - kScrollbarWidth * layout_.scale;
    sb.thumbRect = D2D1::RectF(thumbLeft, sb.thumbTop, thumbRight, sb.thumbTop + sb.thumbH);
    sb.hitRect = D2D1::RectF(
        thumbLeft - 10.0f * layout_.scale,
        std::max(sb.trackTop, sb.thumbTop - 4.0f * layout_.scale),
        viewport.right,
        std::min(trackBottom, sb.thumbTop + sb.thumbH + 4.0f * layout_.scale));
    return sb;
}

void PromptDialog::DrawScrollContent(ID2D1DeviceContext* rt)
{
    const D2D1_RECT_F& viewport = layout_.scrollViewport;
    if (viewport.bottom - viewport.top <= 0.0f)
        return;

    rt->PushAxisAlignedClip(&viewport, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    D2D1_MATRIX_3X2_F old;
    rt->GetTransform(&old);
    // Apply DIP-space scroll translation before the DPI/animation transform.
    rt->SetTransform(D2D1::Matrix3x2F::Translation(0.0f, -scrollOffset_) * old);

    const float padX = kContentPadX * layout_.scale;
    const float contentWidth = std::max(1.0f, (layout_.body.right - layout_.body.left) - 2.0f * padX);
    const float contentOnlyHeight =
        std::max(0.0f, MeasureContentHeight(contentWidth) - (kContentPadTop + kContentPadBottom) * layout_.scale);
    const D2D1_RECT_F contentRect = D2D1::RectF(
        layout_.body.left + padX,
        layout_.body.top + kContentPadTop * layout_.scale,
        layout_.body.right - padX,
        layout_.body.top + kContentPadTop * layout_.scale + contentOnlyHeight);

    if (customContent_)
        customContent_->Draw(rt, contentRect);
    else
        DrawDefaultContent(rt, contentRect);

    rt->SetTransform(old);
    rt->PopAxisAlignedClip();

    if (CanScroll())
    {
        const ScrollbarMetrics sb = ComputeScrollbarMetrics();
        D2D1_ROUNDED_RECT thumb{};
        thumb.rect = sb.thumbRect;
        thumb.radiusX = kScrollbarWidth * layout_.scale * 0.5f;
        thumb.radiusY = kScrollbarWidth * layout_.scale * 0.5f;
        rt->FillRoundedRectangle(thumb, scrollThumbBrush_.Get());
    }
}

void PromptDialog::DrawButtons(ID2D1DeviceContext* rt)
{
    if (props.variant == DialogVariant::Single)
    {
        if (layout_.single.visible)
        {
            DrawButton(rt, layout_.single.rect, BtnKind::White, BtnIcon::None,
                       okTextLayout_.Get(), hoverArea_ == DialogHitArea::SingleButton,
                       pressed_ == PressedButton::Single);
        }
        return;
    }

    if (layout_.cancel.visible)
    {
        DrawButton(rt, layout_.cancel.rect, BtnKind::White, BtnIcon::X,
                   cancelTextLayout_.Get(), hoverArea_ == DialogHitArea::CancelButton,
                   pressed_ == PressedButton::Cancel);
    }
    if (layout_.ok.visible)
    {
        DrawButton(rt, layout_.ok.rect, BtnKind::Orange, BtnIcon::Check,
                   okTextLayout_.Get(), hoverArea_ == DialogHitArea::OkButton,
                   pressed_ == PressedButton::Ok);
    }
}

void PromptDialog::DrawButton(ID2D1DeviceContext* rt, D2D1_RECT_F rect, BtnKind kind,
                             BtnIcon icon, IDWriteTextLayout* textLayout,
                             bool hovered, bool pressed) const
{
    const bool isWhite = (kind == BtnKind::White);

    if (pressed)
    {
        rect.top += 3.0f;
        rect.bottom += 3.0f;
    }

    auto capsule = [&](D2D1_RECT_F r)
    {
        D2D1_ROUNDED_RECT rr{};
        rr.rect = r;
        rr.radiusX = (r.bottom - r.top) * 0.5f;
        rr.radiusY = (r.bottom - r.top) * 0.5f;
        return rr;
    };

    for (int i = 0; i < 4; ++i)
    {
        const float dy = (1.0f + 2.0f * static_cast<float>(i)) * layout_.scale;
        rt->FillRoundedRectangle(
            capsule(D2D1::RectF(rect.left + 2.0f * layout_.scale, rect.top + dy,
                                rect.right - 2.0f * layout_.scale, rect.bottom + dy)),
            shadowLayers_[i].Get());
    }

    const D2D1_POINT_2F t0 = D2D1::Point2F(rect.left, rect.top);
    const D2D1_POINT_2F tb = D2D1::Point2F(rect.left, rect.bottom);
    ComPtr<ID2D1LinearGradientBrush> border = isWhite
        ? D2dDialogUtils::CreateLinearGradient(rt, t0, tb, {{0.00f, Color(0xFDFEFF)},
                                                  {0.55f, Color(0xCFD6DA)},
                                                  {1.00f, Color(0x878F97)}})
        : D2dDialogUtils::CreateLinearGradient(rt, t0, tb, {{0.00f, Color(0xFFC94F)},
                                                  {0.55f, Color(0xF78E1E)},
                                                  {1.00f, Color(0xE04A17)}});
    rt->FillRoundedRectangle(capsule(rect), border.Get());

    D2D1_RECT_F inner = D2D1::RectF(rect.left + kBorderWidth * layout_.scale,
                                    rect.top + kBorderWidth * layout_.scale,
                                    rect.right - kBorderWidth * layout_.scale,
                                    rect.bottom - kBorderWidth * layout_.scale);
    D2D1_ROUNDED_RECT innerRR = capsule(inner);

    ComPtr<ID2D1LinearGradientBrush> fill = isWhite
        ? D2dDialogUtils::CreateLinearGradient(rt, t0, tb, {{0.00f, Color(0xFFFFFF)},
                                                  {0.60f, Color(0xFDFDFD)},
                                                  {1.00f, Color(0xEEF1F1)}})
        : D2dDialogUtils::CreateLinearGradient(rt, D2D1::Point2F(rect.left, rect.bottom),
                                     D2D1::Point2F(rect.right, rect.top),
                                     {{0.00f, Color(0xFF5636)},
                                      {0.36f, Color(0xFF792D)},
                                      {0.67f, Color(0xFFA223)},
                                      {1.00f, Color(0xFFB327)}});
    rt->FillRoundedRectangle(innerRR, fill.Get());

    const float hlH = std::max((inner.bottom - inner.top) * 0.10f, 0.0f);
    if (hlH > 0.0f)
    {
        ComPtr<ID2D1LinearGradientBrush> hl = isWhite
            ? D2dDialogUtils::CreateLinearGradient(rt,
                D2D1::Point2F(inner.left, inner.top), D2D1::Point2F(inner.left, inner.top + hlH),
                {{0.00f, Color(0xFFFFFF, 0.70f)},
                 {0.40f, Color(0xFFFFFF, 0.25f)},
                 {1.00f, Color(0xFFFFFF, 0.00f)}})
            : D2dDialogUtils::CreateLinearGradient(rt,
                D2D1::Point2F(inner.left, inner.top), D2D1::Point2F(inner.left, inner.top + hlH),
                {{0.00f, Color(0xFFDD90, 0.60f)},
                 {0.40f, Color(0xFFDD90, 0.20f)},
                 {1.00f, Color(0xFFDD90, 0.00f)}});
        rt->FillRoundedRectangle(innerRR, hl.Get());
    }

    if (hovered)
        rt->FillRoundedRectangle(innerRR, hoverWashBrush_.Get());

    DWRITE_TEXT_METRICS tm{};
    if (textLayout)
        textLayout->GetMetrics(&tm);

    const float iconW = ((icon == BtnIcon::X) ? 32.0f
                         : (icon == BtnIcon::Check) ? 44.0f : 0.0f) *
                        layout_.scale;
    const float iconH = ((icon == BtnIcon::X) ? 32.0f : 36.0f) * layout_.scale;
    const float gap = ((icon == BtnIcon::None) ? 0.0f : 22.0f) * layout_.scale;
    const float totalW = iconW + gap + tm.width;
    const float x0 = (rect.left + rect.right) * 0.5f - totalW * 0.5f;
    const float cy = (rect.top + rect.bottom) * 0.5f;

    ID2D1Brush* iconBrush = isWhite ? iconCancelBrush_.Get() : iconOkBrush_.Get();

    if (icon == BtnIcon::X)
    {
        const float bx = x0, by = cy - iconH * 0.5f;
        rt->DrawLine(D2D1::Point2F(bx + 6 * layout_.scale, by + 6 * layout_.scale),
                     D2D1::Point2F(bx + 26 * layout_.scale, by + 26 * layout_.scale),
                     iconBrush, 6.0f * layout_.scale, roundStroke_.Get());
        rt->DrawLine(D2D1::Point2F(bx + 26 * layout_.scale, by + 6 * layout_.scale),
                     D2D1::Point2F(bx + 6 * layout_.scale, by + 26 * layout_.scale),
                     iconBrush, 6.0f * layout_.scale, roundStroke_.Get());
    }
    else if (icon == BtnIcon::Check)
    {
        const float bx = x0, by = cy - iconH * 0.5f;
        rt->DrawLine(D2D1::Point2F(bx + 4 * layout_.scale, by + 20 * layout_.scale),
                     D2D1::Point2F(bx + 15 * layout_.scale, by + 31 * layout_.scale),
                     iconBrush, 8.0f * layout_.scale, roundStroke_.Get());
        rt->DrawLine(D2D1::Point2F(bx + 15 * layout_.scale, by + 31 * layout_.scale),
                     D2D1::Point2F(bx + 40 * layout_.scale, by + 4 * layout_.scale),
                     iconBrush, 8.0f * layout_.scale, roundStroke_.Get());
    }

    if (textLayout)
    {
        rt->DrawTextLayout(
            D2D1::Point2F(x0 + iconW + gap, cy - tm.height * 0.5f),
            textLayout, isWhite ? btnCancelTextBrush_.Get() : btnOkTextBrush_.Get(),
            D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }
}

void PromptDialog::DrawDefaultContent(ID2D1DeviceContext* rt, const D2D1_RECT_F& contentRect) const
{
    float y = contentRect.top;
    if (msgLayout_)
    {
        rt->DrawTextLayout(D2D1::Point2F(contentRect.left, y), msgLayout_.Get(), msgBrush_.Get());
        y += msgH_ + kWarnGap * layout_.scale;
    }
    if (warnLayout_)
        rt->DrawTextLayout(D2D1::Point2F(contentRect.left, y), warnLayout_.Get(), warnBrush_.Get());
}

// ==================== Interaction ====================

DialogHitArea PromptDialog::HitTest(D2D1_POINT_2F pt) const
{
    if (layout_.cancel.visible && Contains(layout_.cancel.rect, pt))
        return DialogHitArea::CancelButton;
    if (layout_.ok.visible && Contains(layout_.ok.rect, pt))
        return DialogHitArea::OkButton;
    if (layout_.single.visible && Contains(layout_.single.rect, pt))
        return DialogHitArea::SingleButton;
    if (CanScroll() && Contains(ComputeScrollbarMetrics().hitRect, pt))
        return DialogHitArea::ScrollThumb;
    if (Contains(layout_.scrollViewport, pt))
        return DialogHitArea::ScrollArea;
    if (Contains(layout_.body, pt) || Contains(layout_.header, pt))
        return DialogHitArea::DialogBody;
    return DialogHitArea::Backdrop;
}

bool PromptDialog::OnLButtonDown(D2D1_POINT_2F pt)
{
    if (state_ != DialogAnimState::Shown && state_ != DialogAnimState::Showing)
        return false;

    switch (HitTest(pt))
    {
    case DialogHitArea::CancelButton:
        pressed_ = PressedButton::Cancel;
        return true;
    case DialogHitArea::OkButton:
        pressed_ = PressedButton::Ok;
        return true;
    case DialogHitArea::SingleButton:
        pressed_ = PressedButton::Single;
        return true;
    case DialogHitArea::ScrollThumb:
        if (CanScroll())
        {
            draggingThumb_ = true;
            draggingScroll_ = false;
            dragStartY_ = pt.y;
            dragStartScroll_ = scrollOffset_;
        }
        return true;
    case DialogHitArea::ScrollArea:
        if (CanScroll())
        {
            draggingScroll_ = true;
            draggingThumb_ = false;
            dragStartY_ = pt.y;
            dragStartScroll_ = scrollOffset_;
        }
        return true;
    case DialogHitArea::Backdrop:
        if (props.closeOnBackdrop)
        {
            const uint64_t gen = showGeneration_;
            if (events.onClose)
                events.onClose();
            if (gen == showGeneration_)
                Hide();
        }
        return true;
    default:
        return false;
    }
}

bool PromptDialog::OnLButtonUp(D2D1_POINT_2F pt)
{
    if (state_ != DialogAnimState::Shown && state_ != DialogAnimState::Showing)
        return false;

    if (draggingThumb_ || draggingScroll_)
    {
        draggingThumb_ = false;
        draggingScroll_ = false;
        return true;
    }

    if (pressed_ == PressedButton::None)
        return false;

    const PressedButton clicked = pressed_;
    pressed_ = PressedButton::None;

    const DialogHitArea hit = HitTest(pt);
    const bool match =
        (clicked == PressedButton::Cancel && hit == DialogHitArea::CancelButton) ||
        (clicked == PressedButton::Ok && hit == DialogHitArea::OkButton) ||
        (clicked == PressedButton::Single && hit == DialogHitArea::SingleButton);
    if (match)
    {
        const uint64_t gen = showGeneration_;
        if (clicked == PressedButton::Cancel)
        {
            if (events.onCancel)
                events.onCancel();
        }
        else if (events.onConfirm)
        {
            events.onConfirm();
        }
        if (gen == showGeneration_)
            Hide();
    }
    return true;
}

bool PromptDialog::OnMouseMove(D2D1_POINT_2F pt)
{
    if (state_ == DialogAnimState::Hidden)
        return false;

    if ((state_ == DialogAnimState::Shown || state_ == DialogAnimState::Showing) && draggingThumb_)
    {
        const ScrollbarMetrics sb = ComputeScrollbarMetrics();
        if (sb.maxThumbTop > 0.0f && maxScroll_ > 0.0f)
        {
            const float deltaY = pt.y - dragStartY_;
            scrollOffset_ = dragStartScroll_ + deltaY * (maxScroll_ / sb.maxThumbTop);
            scrollOffset_ = std::clamp(scrollOffset_, 0.0f, maxScroll_);
        }
        return true;
    }

    if ((state_ == DialogAnimState::Shown || state_ == DialogAnimState::Showing) && draggingScroll_)
    {
        scrollOffset_ = dragStartScroll_ + (dragStartY_ - pt.y);
        scrollOffset_ = std::clamp(scrollOffset_, 0.0f, maxScroll_);
        return true;
    }

    DialogHitArea hit = DialogHitArea::None;
    if (state_ == DialogAnimState::Shown || state_ == DialogAnimState::Showing)
    {
        hit = HitTest(pt);
        if (hit != DialogHitArea::CancelButton && hit != DialogHitArea::OkButton &&
            hit != DialogHitArea::SingleButton)
            hit = DialogHitArea::None;
    }
    hoverArea_ = hit;
    return state_ == DialogAnimState::Shown || state_ == DialogAnimState::Showing;
}

void PromptDialog::OnMouseLeave()
{
    hoverArea_ = DialogHitArea::None;
}

void PromptDialog::ResetInteraction()
{
    trackingMouse_ = false;
    if (pressed_ == PressedButton::None && hoverArea_ == DialogHitArea::None &&
        !draggingScroll_ && !draggingThumb_)
        return;
    pressed_ = PressedButton::None;
    hoverArea_ = DialogHitArea::None;
    draggingScroll_ = false;
    draggingThumb_ = false;
    if (overlay_)
        overlay_->RequestRender();
}

bool PromptDialog::OnMouseWheel(D2D1_POINT_2F pt, int wheelDelta)
{
    if (state_ != DialogAnimState::Shown && state_ != DialogAnimState::Showing)
        return false;
    const DialogHitArea hit = HitTest(pt);
    if (hit != DialogHitArea::ScrollArea && hit != DialogHitArea::ScrollThumb)
        return false;

    scrollOffset_ -= static_cast<float>(wheelDelta) * 80.0f * scale_ / 120.0f;
    scrollOffset_ = std::clamp(scrollOffset_, 0.0f, maxScroll_);
    return true;
}
