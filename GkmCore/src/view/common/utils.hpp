#pragma once

#include "core/config/enums.hpp"

#include <d2d1_1.h>
#include <dwrite.h>
#include <windows.h>
#include <wrl/client.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <string>

namespace D2dUI {
using Microsoft::WRL::ComPtr;

using AccentTheme = Config::Enums::UIAccentTheme;

enum class Locale {
    Zh = 0,
    En = 1,
};

inline D2D1_COLOR_F HexColor(uint32_t rgb, float alpha = 1.0f) {
    return D2D1::ColorF(rgb, alpha);
}

inline D2D1_COLOR_F RgbaColor(uint8_t r, uint8_t g, uint8_t b, float alpha = 1.0f) {
    return D2D1::ColorF(r / 255.0f, g / 255.0f, b / 255.0f, alpha);
}

inline void AddRoundedRectFigure(
    ID2D1GeometrySink* sink,
    D2D1_RECT_F r,
    float topLeft,
    float topRight,
    float bottomRight,
    float bottomLeft)
{
    const float w = r.right - r.left;
    const float h = r.bottom - r.top;
    const float maxRadius = std::min(w, h) * 0.5f;
    topLeft = std::clamp(topLeft, 0.0f, maxRadius);
    topRight = std::clamp(topRight, 0.0f, maxRadius);
    bottomRight = std::clamp(bottomRight, 0.0f, maxRadius);
    bottomLeft = std::clamp(bottomLeft, 0.0f, maxRadius);

    auto addArc = [&](D2D1_POINT_2F to, float radius) {
        if (radius > 0.001f) {
            sink->AddArc(D2D1::ArcSegment(
                to, D2D1::SizeF(radius, radius), 0.0f,
                D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
        } else {
            sink->AddLine(to);
        }
    };

    sink->BeginFigure(D2D1::Point2F(r.left + topLeft, r.top), D2D1_FIGURE_BEGIN_FILLED);
    sink->AddLine(D2D1::Point2F(r.right - topRight, r.top));
    addArc(D2D1::Point2F(r.right, r.top + topRight), topRight);
    sink->AddLine(D2D1::Point2F(r.right, r.bottom - bottomRight));
    addArc(D2D1::Point2F(r.right - bottomRight, r.bottom), bottomRight);
    sink->AddLine(D2D1::Point2F(r.left + bottomLeft, r.bottom));
    addArc(D2D1::Point2F(r.left, r.bottom - bottomLeft), bottomLeft);
    sink->AddLine(D2D1::Point2F(r.left, r.top + topLeft));
    addArc(D2D1::Point2F(r.left + topLeft, r.top), topLeft);
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
}

struct AccentPalette {
    D2D1_COLOR_F accent{};
    D2D1_COLOR_F accentSubtle{};
    D2D1_COLOR_F accentSubtleBorder{};
    D2D1_COLOR_F accentHoverBorder{};
    D2D1_COLOR_F accentPressedBg{};
};

inline AccentPalette GetPanelAccentPalette(AccentTheme theme) {
    if (theme == AccentTheme::Orange) {
        return {
            HexColor(0xF78E1E),
            RgbaColor(247, 142, 30, 0.133f),
            RgbaColor(247, 142, 30, 0.333f),
            RgbaColor(247, 142, 30, 0.251f),
            RgbaColor(247, 142, 30, 0.208f),
        };
    }
    return {
        HexColor(0x6BCDD3),
        RgbaColor(107, 205, 211, 0.133f),
        RgbaColor(107, 205, 211, 0.333f),
        RgbaColor(107, 205, 211, 0.251f),
        RgbaColor(107, 205, 211, 0.208f),
    };
}

inline bool ContainsPt(D2D1_RECT_F r, D2D1_POINT_2F p) {
    return p.x >= r.left && p.x < r.right && p.y >= r.top && p.y < r.bottom;
}

inline float ElapsedMs(std::chrono::steady_clock::time_point a, std::chrono::steady_clock::time_point b) {
    return std::chrono::duration<float, std::milli>(b - a).count();
}

inline float EaseOutCubic(float t) {
    const float u = std::clamp(t, 0.0f, 1.0f);
    const float inv = 1.0f - u;
    return 1.0f - inv * inv * inv;
}

inline D2D1_COLOR_F LerpColor(D2D1_COLOR_F a, D2D1_COLOR_F b, float t) {
    const float u = std::clamp(t, 0.0f, 1.0f);
    return D2D1::ColorF(
        a.r + (b.r - a.r) * u,
        a.g + (b.g - a.g) * u,
        a.b + (b.b - a.b) * u,
        a.a + (b.a - a.a) * u);
}

inline float SnapByStep(float val, float minVal, float maxVal, float step) {
    const float steps = std::round((val - minVal) / step);
    const float snapped = minVal + steps * step;
    const float rounded = std::round(snapped * 1000.0f) / 1000.0f;
    return std::clamp(rounded, minVal, maxVal);
}

inline float MeasureWidth(IDWriteFactory* dw, IDWriteTextFormat* fmt, const std::wstring& text) {
    if (!dw || !fmt || text.empty()) return 0.0f;
    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(dw->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), fmt, 2000.0f, 200.0f, &layout))) {
        return 0.0f;
    }
    DWRITE_TEXT_METRICS tm{};
    layout->GetMetrics(&tm);
    return tm.widthIncludingTrailingWhitespace;
}

inline ComPtr<IDWriteTextFormat> MakeFont(
    IDWriteFactory* dw,
    const wchar_t* family,
    float sizeDip,
    DWRITE_FONT_WEIGHT weight,
    DWRITE_TEXT_ALIGNMENT hAlign = DWRITE_TEXT_ALIGNMENT_LEADING,
    DWRITE_PARAGRAPH_ALIGNMENT vAlign = DWRITE_PARAGRAPH_ALIGNMENT_CENTER)
{
    ComPtr<IDWriteTextFormat> fmt;
    if (!dw) return fmt;
    if (SUCCEEDED(dw->CreateTextFormat(
            family, nullptr, weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
            sizeDip, L"", &fmt))) {
        fmt->SetTextAlignment(hAlign);
        fmt->SetParagraphAlignment(vAlign);
        fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    }
    return fmt;
}

inline ComPtr<ID2D1StrokeStyle> MakeRoundStrokeStyle(ID2D1Factory* factory) {
    ComPtr<ID2D1StrokeStyle> style;
    if (!factory) return style;
    factory->CreateStrokeStyle(
        D2D1::StrokeStyleProperties(
            D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
            D2D1_LINE_JOIN_ROUND, 10.0f, D2D1_DASH_STYLE_SOLID, 0.0f),
        nullptr, 0, &style);
    return style;
}

inline ComPtr<ID2D1LinearGradientBrush> MakeLinearGradient(
    ID2D1RenderTarget* rt,
    D2D1_POINT_2F start,
    D2D1_POINT_2F end,
    const D2D1_GRADIENT_STOP* stops,
    UINT32 count,
    D2D1_GAMMA gamma = D2D1_GAMMA_2_2)
{
    if (!rt || !stops || count == 0) return nullptr;
    ComPtr<ID2D1GradientStopCollection> coll;
    if (FAILED(rt->CreateGradientStopCollection(stops, count, gamma, D2D1_EXTEND_MODE_CLAMP, &coll))) {
        return nullptr;
    }
    ComPtr<ID2D1LinearGradientBrush> brush;
    rt->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(start, end), coll.Get(), &brush);
    return brush;
}

class BrushCache {
public:
    ID2D1SolidColorBrush* Get(ID2D1DeviceContext* dc, D2D1_COLOR_F color) {
        if (!dc) return nullptr;
        if (!brush_ || ownerDc_ != dc) {
            brush_.Reset();
            ownerDc_ = dc;
            if (FAILED(dc->CreateSolidColorBrush(color, &brush_))) {
                ownerDc_ = nullptr;
                return nullptr;
            }
            return brush_.Get();
        }
        brush_->SetColor(color);
        return brush_.Get();
    }

    void Reset() {
        brush_.Reset();
        ownerDc_ = nullptr;
    }

private:
    ComPtr<ID2D1SolidColorBrush> brush_;
    ID2D1DeviceContext* ownerDc_ = nullptr;
};

struct TooltipOverlay {
    bool visible = false;
    std::wstring text;
    float anchorX = 0.0f;
    float anchorY = 0.0f;
    bool bottom = false;
    float opacity = 0.0f;
    std::chrono::steady_clock::time_point animStart{};

    void Show(const std::wstring& tipText, D2D1_RECT_F targetRect, float canvasWidth, bool placeBottom) {
        if (tipText.empty()) {
            Hide();
            return;
        }
        const float rawCx = (targetRect.left + targetRect.right) * 0.5f;
        const float clampedX = std::clamp(rawCx, 76.0f, canvasWidth - 76.0f);
        const float y = placeBottom ? targetRect.bottom : targetRect.top;
        if (!visible || text != tipText || std::abs(anchorX - clampedX) > 1.0f || bottom != placeBottom) {
            visible = true;
            text = tipText;
            anchorX = clampedX;
            anchorY = y;
            bottom = placeBottom;
            opacity = 0.0f;
            animStart = std::chrono::steady_clock::now();
        }
    }

    void Hide() {
        if (visible) {
            visible = false;
            opacity = 0.0f;
        }
    }

    bool StepAndDraw(
        ID2D1DeviceContext* dc,
        IDWriteFactory* dw,
        IDWriteTextFormat* fmt,
        ID2D1SolidColorBrush* br,
        float canvasWidth,
        std::chrono::steady_clock::time_point now)
    {
        if (!visible || text.empty()) return false;
        if (opacity < 1.0f) {
            opacity = EaseOutCubic(ElapsedMs(animStart, now) / 120.0f);
        }
        if (opacity <= 0.01f) {
            return opacity < 0.995f;
        }

        const float tw = MeasureWidth(dw, fmt, text) + 16.0f;
        constexpr float th = 22.0f;
        const float tx = std::clamp(anchorX - tw * 0.5f, 8.0f, canvasWidth - tw - 8.0f);
        const float slide = (1.0f - opacity) * (bottom ? -4.0f : 4.0f);
        const float ty = bottom ? (anchorY + 8.0f + slide) : (anchorY - 8.0f - th + slide);
        const D2D1_RECT_F box = D2D1::RectF(tx, ty, tx + tw, ty + th);

        br->SetColor(RgbaColor(20, 23, 28, 0.94f * opacity));
        dc->FillRoundedRectangle(D2D1::RoundedRect(box, 6.0f, 6.0f), br);
        br->SetColor(RgbaColor(255, 255, 255, 0.18f * opacity));
        dc->DrawRoundedRectangle(D2D1::RoundedRect(box, 6.0f, 6.0f), br, 1.0f);
        br->SetColor(HexColor(0xF9F9FA, opacity));
        dc->DrawText(text.c_str(), static_cast<UINT32>(text.size()), fmt, box, br);

        return opacity < 0.995f;
    }
};

struct ToastOverlay {
    static constexpr float kDurationMs = 1800.0f;

    bool active = false;
    std::wstring text;
    std::chrono::steady_clock::time_point start{};

    void Trigger(const std::wstring& message) {
        active = true;
        text = message;
        start = std::chrono::steady_clock::now();
    }

    bool StepAndDraw(
        ID2D1DeviceContext* dc,
        IDWriteFactory* dw,
        IDWriteTextFormat* fmt,
        ID2D1SolidColorBrush* br,
        D2D1_RECT_F cardRect,
        std::chrono::steady_clock::time_point now)
    {
        if (!active) return false;
        const float el = ElapsedMs(start, now);
        float op = 0.0f;
        float slideY = 0.0f;
        if (el >= kDurationMs + 220.0f) {
            active = false;
            return false;
        }
        if (el < 240.0f) {
            const float u = EaseOutCubic(el / 240.0f);
            op = u;
            slideY = (1.0f - u) * -16.0f;
        } else if (el > kDurationMs) {
            const float u = 1.0f - std::clamp((el - kDurationMs) / 220.0f, 0.0f, 1.0f);
            op = u;
            slideY = (1.0f - u) * -16.0f;
        } else {
            op = 1.0f;
        }

        if (op > 0.01f) {
            const float tw = MeasureWidth(dw, fmt, text) + 28.0f;
            const float cx = (cardRect.left + cardRect.right) * 0.5f;
            const float top = cardRect.top - 14.0f + slideY;
            const D2D1_RECT_F box = D2D1::RectF(cx - tw * 0.5f, top, cx + tw * 0.5f, top + 30.0f);
            br->SetColor(RgbaColor(26, 28, 31, 0.933f * op));
            dc->FillRoundedRectangle(D2D1::RoundedRect(box, 15.0f, 15.0f), br);
            br->SetColor(HexColor(0x556877, op));
            dc->DrawRoundedRectangle(D2D1::RoundedRect(box, 15.0f, 15.0f), br, 1.0f);
            br->SetColor(HexColor(0xF9F9FA, op));
            dc->DrawText(text.c_str(), static_cast<UINT32>(text.size()), fmt, box, br);
        }
        return active;
    }
};

struct ContextMenuOverlay {
    bool visible = false;
    D2D1_RECT_F rect{};
    D2D1_RECT_F itemRect{};

    void Open(D2D1_POINT_2F pt, float canvasW, float canvasH, float menuW = 136.0f, float menuH = 42.0f) {
        const float mx = std::clamp(pt.x, 8.0f, canvasW - menuW - 8.0f);
        const float my = std::clamp(pt.y, 8.0f, canvasH - menuH - 8.0f);
        visible = true;
        rect = D2D1::RectF(mx, my, mx + menuW, my + menuH);
        itemRect = D2D1::RectF(mx + 4.0f, my + 4.0f, mx + menuW - 4.0f, my + menuH - 4.0f);
    }

    bool Close() {
        if (!visible) return false;
        visible = false;
        return true;
    }

    void Draw(
        ID2D1DeviceContext* dc,
        ID2D1SolidColorBrush* br,
        IDWriteTextFormat* fmt,
        const std::wstring& closeLabel,
        bool itemHovered) const
    {
        if (!visible) return;
        br->SetColor(HexColor(0x17191C));
        dc->FillRoundedRectangle(D2D1::RoundedRect(rect, 8.0f, 8.0f), br);
        br->SetColor(HexColor(0x777B7D));
        dc->DrawRoundedRectangle(D2D1::RoundedRect(rect, 8.0f, 8.0f), br, 1.0f);
        if (itemHovered) {
            br->SetColor(RgbaColor(255, 255, 255, 0.125f));
            dc->FillRoundedRectangle(D2D1::RoundedRect(itemRect, 5.0f, 5.0f), br);
        }
        br->SetColor(HexColor(0xF9F9FA));
        dc->DrawText(
            closeLabel.c_str(),
            static_cast<UINT32>(closeLabel.size()),
            fmt,
            D2D1::RectF(itemRect.left + 10.0f, itemRect.top, itemRect.right - 10.0f, itemRect.bottom),
            br);
    }
};

struct TextEditState {
    bool focused = false;
    std::wstring text;
    size_t caret = 0;
    size_t selAnchor = 0;
    bool hasSelection = false;
    std::chrono::steady_clock::time_point blinkOrigin{};

    void BeginFocus(const std::wstring& initialText) {
        focused = true;
        text = initialText;
        selAnchor = 0;
        caret = text.size();
        hasSelection = !text.empty();
        blinkOrigin = std::chrono::steady_clock::now();
    }

    void Blur(const std::wstring& resetText) {
        focused = false;
        hasSelection = false;
        text = resetText;
        caret = text.size();
    }

    void SelectAll() {
        selAnchor = 0;
        caret = text.size();
        hasSelection = !text.empty();
        blinkOrigin = std::chrono::steady_clock::now();
    }

    void DeleteSelection() {
        if (!hasSelection) return;
        const size_t s0 = std::min(selAnchor, caret);
        const size_t s1 = std::max(selAnchor, caret);
        text.erase(s0, s1 - s0);
        caret = s0;
        hasSelection = false;
    }

    bool HandleNavigationKey(WPARAM vk, bool ctrl, bool& outTextChanged) {
        outTextChanged = false;
        blinkOrigin = std::chrono::steady_clock::now();
        if (vk == 'A' && ctrl) {
            SelectAll();
            return true;
        }
        if (vk == VK_LEFT) {
            hasSelection = false;
            if (caret > 0) --caret;
            return true;
        }
        if (vk == VK_RIGHT) {
            hasSelection = false;
            if (caret < text.size()) ++caret;
            return true;
        }
        if (vk == VK_HOME) {
            hasSelection = false;
            caret = 0;
            return true;
        }
        if (vk == VK_END) {
            hasSelection = false;
            caret = text.size();
            return true;
        }
        if (vk == VK_BACK) {
            if (hasSelection) {
                DeleteSelection();
                outTextChanged = true;
            } else if (caret > 0) {
                text.erase(caret - 1, 1);
                --caret;
                outTextChanged = true;
            }
            return true;
        }
        if (vk == VK_DELETE) {
            if (hasSelection) {
                DeleteSelection();
                outTextChanged = true;
            } else if (caret < text.size()) {
                text.erase(caret, 1);
                outTextChanged = true;
            }
            return true;
        }
        return false;
    }
};

inline void DrawTextEditContents(
    ID2D1DeviceContext* dc,
    IDWriteFactory* dw,
    IDWriteTextFormat* fmt,
    ID2D1SolidColorBrush* br,
    const TextEditState& edit,
    const std::wstring& displayText,
    D2D1_RECT_F textRect,
    D2D1_COLOR_F accentCol,
    float alpha,
    std::chrono::steady_clock::time_point now,
    float caretInsetY = 6.0f,
    D2D1_COLOR_F textColor = HexColor(0xF9F9FA))
{
    if (!dw || !fmt || textRect.right <= textRect.left) return;

    ComPtr<IDWriteTextLayout> layout;
    const float w = textRect.right - textRect.left;
    const float h = textRect.bottom - textRect.top;
    if (FAILED(dw->CreateTextLayout(displayText.c_str(), static_cast<UINT32>(displayText.size()), fmt, w, h, &layout))) {
        return;
    }

    if (edit.focused && edit.hasSelection && !displayText.empty()) {
        const size_t s0 = std::min(edit.selAnchor, edit.caret);
        const size_t s1 = std::max(edit.selAnchor, edit.caret);
        if (s1 > s0) {
            DWRITE_HIT_TEST_METRICS m0{}, m1{};
            float x0 = 0.0f, y0 = 0.0f, x1 = 0.0f, y1 = 0.0f;
            layout->HitTestTextPosition(static_cast<UINT32>(s0), FALSE, &x0, &y0, &m0);
            layout->HitTestTextPosition(static_cast<UINT32>(s1), FALSE, &x1, &y1, &m1);
            const float selL = textRect.left + std::min(x0, x1);
            const float selR = textRect.left + std::max(x0, x1);
            D2D1_COLOR_F selBg = accentCol;
            selBg.a = 0.36f * alpha;
            br->SetColor(selBg);
            dc->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(selL, textRect.top + caretInsetY, selR, textRect.bottom - caretInsetY), 2.0f, 2.0f),
                br);
        }
    }

    D2D1_COLOR_F fgCol = textColor;
    fgCol.a *= alpha;
    br->SetColor(fgCol);
    dc->DrawTextLayout(D2D1::Point2F(textRect.left, textRect.top), layout.Get(), br);

    if (edit.focused) {
        constexpr float kBlinkCycleMs = 1060.0f;
        if (std::fmod(ElapsedMs(edit.blinkOrigin, now), kBlinkCycleMs) < kBlinkCycleMs * 0.5f) {
            DWRITE_HIT_TEST_METRICS cm{};
            float cx = 0.0f, cy = 0.0f;
            const UINT32 caretPos = static_cast<UINT32>(std::min(edit.caret, displayText.size()));
            layout->HitTestTextPosition(caretPos, FALSE, &cx, &cy, &cm);
            const float drawX = std::clamp(textRect.left + cx, textRect.left, textRect.right + 1.0f);
            br->SetColor(fgCol);
            dc->DrawLine(
                D2D1::Point2F(drawX, textRect.top + caretInsetY + 1.0f),
                D2D1::Point2F(drawX, textRect.bottom - caretInsetY - 1.0f),
                br, 1.2f);
        }
    }
}

inline void DrawCardShell(ID2D1DeviceContext* dc, ID2D1SolidColorBrush* br, D2D1_RECT_F cardRect) {
    br->SetColor(RgbaColor(37, 40, 43, 0.878f));
    dc->FillRoundedRectangle(D2D1::RoundedRect(cardRect, 22.0f, 22.0f), br);
    br->SetColor(HexColor(0x777B7D));
    dc->DrawRoundedRectangle(D2D1::RoundedRect(cardRect, 22.0f, 22.0f), br, 1.0f);
}

inline void DrawToggleSwitch(
    ID2D1DeviceContext* dc,
    ID2D1SolidColorBrush* br,
    D2D1_RECT_F rect,
    double springVal,
    bool hovered,
    bool pressed)
{
    const float t = static_cast<float>(std::clamp(springVal, 0.0, 1.0));
    const float alpha = hovered ? 0.88f : 1.0f;
    if (t < 0.99f) {
        br->SetColor(RgbaColor(179, 182, 186, (1.0f - t) * alpha));
        dc->DrawRoundedRectangle(D2D1::RoundedRect(
            D2D1::RectF(rect.left + 1.0f, rect.top + 1.0f, rect.right - 1.0f, rect.bottom - 1.0f),
            10.0f, 10.0f), br, 2.0f);
    }
    if (t > 0.01f) {
        br->SetColor(RgbaColor(249, 249, 250, t * alpha));
        dc->FillRoundedRectangle(D2D1::RoundedRect(rect, 11.0f, 11.0f), br);
    }
    const float thumbCx = rect.left + 10.0f + t * 24.0f;
    const float thumbCy = (rect.top + rect.bottom) * 0.5f;
    const float thumbR = pressed ? 6.2f : 5.5f;
    br->SetColor(LerpColor(HexColor(0xB3B6BA, alpha), HexColor(0x292D31, alpha), t));
    dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(thumbCx, thumbCy), thumbR, thumbR), br);
}

inline void DrawModernSlider(
    ID2D1DeviceContext* dc,
    ID2D1SolidColorBrush* br,
    D2D1_RECT_F sr,
    float ratio,
    bool dragging,
    D2D1_COLOR_F accentCol,
    float alpha = 1.0f)
{
    const float scy = (sr.top + sr.bottom) * 0.5f;
    const float trackL = sr.left + 4.5f;
    const float trackR = sr.right - 4.5f;
    const float usable = std::max(1.0f, (sr.right - sr.left) - 26.0f);
    const float clampedRatio = std::clamp(ratio, 0.0f, 1.0f);
    const float thumbCx = sr.left + 13.0f + usable * clampedRatio;

    br->SetColor(HexColor(0x969899, alpha));
    dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(trackL, scy - 2.5f, trackR, scy + 2.5f), 2.5f, 2.5f), br);

    D2D1_COLOR_F fillCol = accentCol;
    fillCol.a *= alpha;
    br->SetColor(fillCol);
    dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(trackL, scy - 2.5f, thumbCx, scy + 2.5f), 2.5f, 2.5f), br);

    const float outerR = dragging ? 14.0f : 13.0f;
    br->SetColor(HexColor(0x454E52, alpha));
    dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(thumbCx, scy), outerR, outerR), br);
    br->SetColor(fillCol);
    dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(thumbCx, scy), outerR - 6.0f, outerR - 6.0f), br);
}

inline void DrawResetBadge(
    ID2D1DeviceContext* dc,
    ID2D1SolidColorBrush* br,
    IDWriteTextFormat* fmt,
    D2D1_RECT_F rect,
    const std::wstring& text,
    bool hovered,
    bool pressed,
    D2D1_COLOR_F accentCol,
    float alpha = 1.0f)
{
    br->SetColor(pressed
        ? HexColor(0x202326, alpha)
        : (hovered ? HexColor(0x292D32, alpha) : HexColor(0x1C1F22, alpha)));
    dc->FillRoundedRectangle(D2D1::RoundedRect(rect, 5.0f, 5.0f), br);

    D2D1_COLOR_F bCol = (hovered || pressed) ? accentCol : HexColor(0x4C545C);
    bCol.a *= alpha;
    br->SetColor(bCol);
    dc->DrawRoundedRectangle(D2D1::RoundedRect(rect, 5.0f, 5.0f), br, 1.0f);

    D2D1_COLOR_F tCol = accentCol;
    tCol.a *= alpha;
    br->SetColor(tCol);
    dc->DrawText(text.c_str(), static_cast<UINT32>(text.size()), fmt, rect, br);
}

inline void DrawActionButtons(
    ID2D1DeviceContext* dc,
    ID2D1SolidColorBrush* br,
    IDWriteTextFormat* fmtPrimary,
    IDWriteTextFormat* fmtSecondary,
    D2D1_RECT_F primaryRect,
    D2D1_RECT_F secondaryRect,
    const std::wstring& primaryText,
    const std::wstring& secondaryText,
    bool hoverPrimary,
    bool pressPrimary,
    bool hoverSecondary,
    bool pressSecondary,
    D2D1_COLOR_F accentCol)
{
    const float op = pressPrimary ? 0.75f : (hoverPrimary ? 0.88f : 1.0f);
    D2D1_COLOR_F bg = accentCol;
    bg.a *= op;
    br->SetColor(bg);
    dc->FillRoundedRectangle(D2D1::RoundedRect(primaryRect, 8.0f, 8.0f), br);
    br->SetColor(HexColor(0x17191C));
    dc->DrawText(primaryText.c_str(), static_cast<UINT32>(primaryText.size()), fmtPrimary, primaryRect, br);

    br->SetColor(pressSecondary
        ? HexColor(0x25282B)
        : (hoverSecondary ? HexColor(0x383D43) : HexColor(0x2C3035)));
    dc->FillRoundedRectangle(D2D1::RoundedRect(secondaryRect, 8.0f, 8.0f), br);
    br->SetColor(hoverSecondary ? HexColor(0x9AA2AB) : HexColor(0x727C89));
    dc->DrawRoundedRectangle(D2D1::RoundedRect(secondaryRect, 8.0f, 8.0f), br, 1.0f);
    br->SetColor(HexColor(0xF9F9FA));
    dc->DrawText(secondaryText.c_str(), static_cast<UINT32>(secondaryText.size()), fmtSecondary, secondaryRect, br);
}

} // namespace D2dUI
