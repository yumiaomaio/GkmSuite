#pragma once

#include "view/common/utils.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace D2dUI {

enum class StatusTone {
    Neutral,
    Success,
    Warning,
    Error,
    Muted,
};

enum class ButtonVariant {
    Primary,
    Secondary,
    Subtle,
};

namespace detail {

[[nodiscard]] inline float MeasureTextViewWidth(
    IDWriteFactory* dw,
    IDWriteTextFormat* fmt,
    std::wstring_view text)
{
    if (!dw || !fmt || text.empty()) return 0.0f;
    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(dw->CreateTextLayout(
            text.data(),
            static_cast<UINT32>(text.size()),
            fmt,
            4000.0f,
            200.0f,
            &layout))) {
        return 0.0f;
    }
    DWRITE_TEXT_METRICS metrics{};
    layout->GetMetrics(&metrics);
    return metrics.widthIncludingTrailingWhitespace;
}

[[nodiscard]] inline D2D1_RECT_F ComputeSegmentedTabRect(
    D2D1_RECT_F barRect,
    size_t index,
    size_t count,
    float padding,
    float gap)
{
    if (count == 0) return D2D1::RectF(0.0f, 0.0f, 0.0f, 0.0f);
    const float innerL = barRect.left + padding;
    const float innerW = std::max(0.0f, (barRect.right - barRect.left) - padding * 2.0f);
    const float totalGap = gap * static_cast<float>(count - 1);
    const float tabW = std::max(0.0f, (innerW - totalGap) / static_cast<float>(count));
    const float left = innerL + static_cast<float>(index) * (tabW + gap);
    return D2D1::RectF(left, barRect.top + padding, left + tabW, barRect.bottom - padding);
}

inline void DrawDimmedToggleSwitch(
    ID2D1DeviceContext* dc,
    ID2D1SolidColorBrush* br,
    D2D1_RECT_F rect,
    double springVal,
    bool hovered,
    bool pressed,
    float alpha)
{
    const float t = static_cast<float>(std::clamp(springVal, 0.0, 1.0));
    const float effAlpha = (hovered ? 0.88f : 1.0f) * alpha;
    if (t < 0.99f) {
        br->SetColor(RgbaColor(179, 182, 186, (1.0f - t) * effAlpha));
        dc->DrawRoundedRectangle(
            D2D1::RoundedRect(
                D2D1::RectF(rect.left + 1.0f, rect.top + 1.0f, rect.right - 1.0f, rect.bottom - 1.0f),
                10.0f,
                10.0f),
            br,
            2.0f);
    }
    if (t > 0.01f) {
        br->SetColor(RgbaColor(249, 249, 250, t * effAlpha));
        dc->FillRoundedRectangle(D2D1::RoundedRect(rect, 11.0f, 11.0f), br);
    }
    const float thumbCx = rect.left + 10.0f + t * 24.0f;
    const float thumbCy = (rect.top + rect.bottom) * 0.5f;
    const float thumbR = pressed ? 6.2f : 5.5f;
    br->SetColor(LerpColor(HexColor(0xB3B6BA, effAlpha), HexColor(0x292D31, effAlpha), t));
    dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(thumbCx, thumbCy), thumbR, thumbR), br);
}

inline bool WriteClipboardUnicode(HWND hwnd, std::wstring_view text) {
    if (!OpenClipboard(hwnd)) return false;
    const bool emptied = EmptyClipboard() != FALSE;
    if (!emptied) {
        CloseClipboard();
        return false;
    }

    const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!mem) {
        CloseClipboard();
        return false;
    }

    void* dst = GlobalLock(mem);
    if (!dst) {
        GlobalFree(mem);
        CloseClipboard();
        return false;
    }
    if (!text.empty()) {
        std::memcpy(dst, text.data(), text.size() * sizeof(wchar_t));
    }
    static_cast<wchar_t*>(dst)[text.size()] = L'\0';
    GlobalUnlock(mem);

    if (!SetClipboardData(CF_UNICODETEXT, mem)) {
        GlobalFree(mem);
        CloseClipboard();
        return false;
    }
    CloseClipboard();
    return true;
}

inline bool ReadClipboardUnicodeSingleLine(HWND hwnd, std::wstring& outText) {
    outText.clear();
    if (!IsClipboardFormatAvailable(CF_UNICODETEXT)) return false;
    if (!OpenClipboard(hwnd)) return false;

    HANDLE data = GetClipboardData(CF_UNICODETEXT);
    if (!data) {
        CloseClipboard();
        return false;
    }

    // Bound traversal by allocation size in case an external app omits a null terminator.
    const size_t maxChars = GlobalSize(data) / sizeof(wchar_t);
    const auto* src = static_cast<const wchar_t*>(GlobalLock(data));
    if (src && maxChars > 0) {
        outText.reserve(std::min<size_t>(maxChars, 256));
        for (size_t i = 0; i < maxChars && src[i] != L'\0'; ++i) {
            const wchar_t ch = src[i];
            if (ch == L'\r' || ch == L'\n') continue;
            outText.push_back(ch);
        }
    }
    GlobalUnlock(data);
    CloseClipboard();
    return true;
}

} // namespace detail

inline void ComputeSegmentedTabRects(
    D2D1_RECT_F barRect,
    size_t count,
    std::vector<D2D1_RECT_F>& outRects,
    float padding = 3.0f,
    float gap = 3.0f)
{
    outRects.clear();
    if (count == 0) return;
    outRects.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        outRects.push_back(detail::ComputeSegmentedTabRect(barRect, i, count, padding, gap));
    }
}

inline void DrawSegmentedTabs(
    ID2D1DeviceContext* dc,
    ID2D1SolidColorBrush* br,
    IDWriteTextFormat* fmt,
    D2D1_RECT_F barRect,
    std::span<const std::wstring_view> labels,
    int activeIndex,
    int hoveredIndex,
    int pressedIndex,
    const AccentPalette& palette,
    float alpha = 1.0f,
    std::span<const bool> showDot = {},
    IDWriteFactory* dw = nullptr,
    float padding = 3.0f,
    float gap = 3.0f)
{
    if (!dc || !br || !fmt) return;

    br->SetColor(HexColor(0x1B1E22, alpha));
    dc->FillRoundedRectangle(D2D1::RoundedRect(barRect, 10.0f, 10.0f), br);
    br->SetColor(RgbaColor(255, 255, 255, 0.08f * alpha));
    dc->DrawRoundedRectangle(D2D1::RoundedRect(barRect, 10.0f, 10.0f), br, 1.0f);

    const size_t count = labels.size();
    if (count == 0) return;

    for (size_t i = 0; i < count; ++i) {
        const int idx = static_cast<int>(i);
        const bool isActive = (idx == activeIndex);
        const bool isHovered = (idx == hoveredIndex);
        const bool isPressed = (idx == pressedIndex);
        const D2D1_RECT_F tabRect = detail::ComputeSegmentedTabRect(barRect, i, count, padding, gap);

        if (isActive) {
            br->SetColor(HexColor(0x30353B, alpha));
            dc->FillRoundedRectangle(D2D1::RoundedRect(tabRect, 7.0f, 7.0f), br);

            D2D1_COLOR_F tint = isPressed ? palette.accentPressedBg : palette.accentSubtle;
            tint.a *= alpha;
            br->SetColor(tint);
            dc->FillRoundedRectangle(D2D1::RoundedRect(tabRect, 7.0f, 7.0f), br);

            D2D1_COLOR_F border = palette.accentSubtleBorder;
            border.a *= alpha;
            br->SetColor(border);
            dc->DrawRoundedRectangle(D2D1::RoundedRect(tabRect, 7.0f, 7.0f), br, 1.0f);
        } else if (isPressed) {
            D2D1_COLOR_F bg = palette.accentPressedBg;
            bg.a *= alpha;
            br->SetColor(bg);
            dc->FillRoundedRectangle(D2D1::RoundedRect(tabRect, 7.0f, 7.0f), br);

            D2D1_COLOR_F border = palette.accent;
            border.a = 0.45f * alpha;
            br->SetColor(border);
            dc->DrawRoundedRectangle(D2D1::RoundedRect(tabRect, 7.0f, 7.0f), br, 1.0f);
        } else if (isHovered) {
            br->SetColor(RgbaColor(255, 255, 255, 0.06f * alpha));
            dc->FillRoundedRectangle(D2D1::RoundedRect(tabRect, 7.0f, 7.0f), br);

            D2D1_COLOR_F border = palette.accent;
            border.a = 0.45f * alpha;
            br->SetColor(border);
            dc->DrawRoundedRectangle(D2D1::RoundedRect(tabRect, 7.0f, 7.0f), br, 1.0f);
        }

        const bool hasDot = i < showDot.size() && showDot[i];
        const std::wstring_view label = labels[i];
        const float dotOffset = hasDot ? 5.0f : 0.0f;
        D2D1_RECT_F textRect = tabRect;
        textRect.left -= dotOffset;
        textRect.right -= dotOffset;

        br->SetColor((isActive || isHovered || isPressed)
            ? HexColor(0xF9F9FA, alpha)
            : HexColor(0xCFD1D4, alpha));
        if (!label.empty()) {
            dc->DrawText(label.data(), static_cast<UINT32>(label.size()), fmt, textRect, br);
        }

        if (hasDot) {
            const float midY = (tabRect.top + tabRect.bottom) * 0.5f;
            float dotCx = tabRect.right - 9.0f;
            if (dw && !label.empty()) {
                const float textW = detail::MeasureTextViewWidth(dw, fmt, label);
                dotCx = std::min(tabRect.right - 6.0f, (tabRect.left + tabRect.right) * 0.5f + textW * 0.5f + 4.0f);
            }
            D2D1_COLOR_F dotCol = palette.accent;
            dotCol.a *= alpha;
            br->SetColor(dotCol);
            dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(dotCx, midY), 2.5f, 2.5f), br);
        }
    }
}

inline void DrawSegmentedTabs(
    ID2D1DeviceContext* dc,
    ID2D1SolidColorBrush* br,
    IDWriteTextFormat* fmt,
    D2D1_RECT_F barRect,
    const std::vector<std::wstring>& labels,
    int activeIndex,
    int hoveredIndex,
    int pressedIndex,
    const AccentPalette& palette,
    float alpha = 1.0f,
    std::span<const bool> showDot = {},
    IDWriteFactory* dw = nullptr,
    float padding = 3.0f,
    float gap = 3.0f)
{
    if (labels.size() <= 8) {
        std::array<std::wstring_view, 8> views{};
        for (size_t i = 0; i < labels.size(); ++i) {
            views[i] = labels[i];
        }
        DrawSegmentedTabs(
            dc, br, fmt, barRect,
            std::span<const std::wstring_view>(views.data(), labels.size()),
            activeIndex, hoveredIndex, pressedIndex, palette, alpha, showDot, dw, padding, gap);
        return;
    }

    std::vector<std::wstring_view> views;
    views.reserve(labels.size());
    for (const auto& label : labels) {
        views.push_back(label);
    }
    DrawSegmentedTabs(
        dc, br, fmt, barRect,
        views,
        activeIndex, hoveredIndex, pressedIndex, palette, alpha, showDot, dw, padding, gap);
}

[[nodiscard]] inline D2D1_COLOR_F GetStatusToneColor(StatusTone tone) {
    using enum StatusTone;
    switch (tone) {
    case Success: return HexColor(0x5AC48A);
    case Warning: return HexColor(0xF5A623);
    case Error: return HexColor(0xF06464);
    case Muted: return HexColor(0x7D8691);
    case Neutral:
    default: return HexColor(0xB0B8C2);
    }
}

[[nodiscard]] inline float MeasureStatusBadgeWidth(
    IDWriteFactory* dw,
    IDWriteTextFormat* fmt,
    std::wstring_view label)
{
    return 25.0f + detail::MeasureTextViewWidth(dw, fmt, label);
}

inline void DrawStatusBadge(
    ID2D1DeviceContext* dc,
    ID2D1SolidColorBrush* br,
    IDWriteTextFormat* fmt,
    D2D1_RECT_F rect,
    StatusTone tone,
    std::wstring_view label,
    float alpha = 1.0f)
{
    if (!dc || !br || rect.right <= rect.left || rect.bottom <= rect.top) return;

    const float radius = std::min((rect.bottom - rect.top) * 0.5f, 10.0f);
    const D2D1_COLOR_F toneCol = GetStatusToneColor(tone);

    if (tone == StatusTone::Muted) {
        br->SetColor(RgbaColor(255, 255, 255, 0.06f * alpha));
        dc->FillRoundedRectangle(D2D1::RoundedRect(rect, radius, radius), br);
        br->SetColor(RgbaColor(255, 255, 255, 0.12f * alpha));
        dc->DrawRoundedRectangle(D2D1::RoundedRect(rect, radius, radius), br, 1.0f);
    } else {
        D2D1_COLOR_F bg = toneCol;
        bg.a = 0.14f * alpha;
        br->SetColor(bg);
        dc->FillRoundedRectangle(D2D1::RoundedRect(rect, radius, radius), br);

        D2D1_COLOR_F border = toneCol;
        border.a = 0.34f * alpha;
        br->SetColor(border);
        dc->DrawRoundedRectangle(D2D1::RoundedRect(rect, radius, radius), br, 1.0f);
    }

    const float midY = (rect.top + rect.bottom) * 0.5f;
    D2D1_COLOR_F dotCol = toneCol;
    dotCol.a = alpha;
    br->SetColor(dotCol);
    dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(rect.left + 9.0f, midY), 3.0f, 3.0f), br);

    if (fmt && !label.empty()) {
        const D2D1_RECT_F textRect = D2D1::RectF(rect.left + 16.0f, rect.top, rect.right - 7.0f, rect.bottom);
        const D2D1_COLOR_F fg = (tone == StatusTone::Muted)
            ? HexColor(0x9AA2AB, alpha)
            : LerpColor(HexColor(0xF9F9FA, alpha), dotCol, 0.35f);
        br->SetColor(fg);
        dc->DrawText(label.data(), static_cast<UINT32>(label.size()), fmt, textRect, br);
    }
}

inline void DrawInfoCard(
    ID2D1DeviceContext* dc,
    ID2D1SolidColorBrush* br,
    D2D1_RECT_F rect,
    float cornerRadius = 12.0f,
    float alpha = 1.0f,
    D2D1_COLOR_F borderColor = RgbaColor(255, 255, 255, 0.085f))
{
    if (!dc || !br || rect.right <= rect.left || rect.bottom <= rect.top) return;

    br->SetColor(RgbaColor(24, 27, 31, 0.72f * alpha));
    dc->FillRoundedRectangle(D2D1::RoundedRect(rect, cornerRadius, cornerRadius), br);

    D2D1_COLOR_F border = borderColor;
    border.a *= alpha;
    br->SetColor(border);
    dc->DrawRoundedRectangle(D2D1::RoundedRect(rect, cornerRadius, cornerRadius), br, 1.0f);
}

[[nodiscard]] inline bool DrawProgressBar(
    ID2D1DeviceContext* dc,
    ID2D1SolidColorBrush* br,
    D2D1_RECT_F trackRect,
    float progress,
    const AccentPalette& palette,
    std::chrono::steady_clock::time_point now,
    float alpha = 1.0f)
{
    if (!dc || !br) return false;
    const float width = trackRect.right - trackRect.left;
    const float height = trackRect.bottom - trackRect.top;
    if (width <= 0.0f || height <= 0.0f) return false;

    const float radius = height * 0.5f;
    br->SetColor(RgbaColor(16, 18, 22, 0.72f * alpha));
    dc->FillRoundedRectangle(D2D1::RoundedRect(trackRect, radius, radius), br);
    br->SetColor(RgbaColor(255, 255, 255, 0.08f * alpha));
    dc->DrawRoundedRectangle(D2D1::RoundedRect(trackRect, radius, radius), br, 0.8f);

    if (progress >= 0.0f) {
        const float clamped = std::clamp(progress, 0.0f, 1.0f);
        if (clamped > 0.001f) {
            const float fillW = std::min(width, std::max(height, width * clamped));
            const D2D1_RECT_F fillRect = D2D1::RectF(
                trackRect.left, trackRect.top, trackRect.left + fillW, trackRect.bottom);
            D2D1_COLOR_F fill = palette.accent;
            fill.a *= alpha;
            br->SetColor(fill);
            dc->FillRoundedRectangle(D2D1::RoundedRect(fillRect, radius, radius), br);
        }
        return false;
    }

    constexpr double kCycleMs = 1400.0;
    const double ms = std::chrono::duration<double, std::milli>(now.time_since_epoch()).count();
    const float phase = static_cast<float>(std::fmod(std::fmod(ms, kCycleMs) + kCycleMs, kCycleMs) / kCycleMs);
    auto smoothStep = [](float t) {
        const float u = std::clamp(t, 0.0f, 1.0f);
        return u * u * (3.0f - 2.0f * u);
    };

    const float tail = smoothStep((phase - 0.28f) * 1.45f);
    const float head = smoothStep(phase * 1.35f);
    if (head > tail + 0.001f) {
        const float pillL = trackRect.left + width * tail;
        const float pillR = std::min(trackRect.right, std::max(pillL + height, trackRect.left + width * head));
        const D2D1_RECT_F pillRect = D2D1::RectF(pillL, trackRect.top, pillR, trackRect.bottom);
        D2D1_COLOR_F fill = palette.accent;
        fill.a *= 0.92f * alpha;
        br->SetColor(fill);
        dc->FillRoundedRectangle(D2D1::RoundedRect(pillRect, radius, radius), br);
    }
    return true;
}

inline void DrawButton(
    ID2D1DeviceContext* dc,
    ID2D1SolidColorBrush* br,
    IDWriteTextFormat* fmt,
    D2D1_RECT_F rect,
    std::wstring_view label,
    ButtonVariant variant,
    bool hovered,
    bool pressed,
    bool disabled,
    const AccentPalette& palette,
    float cornerRadius = 8.0f,
    float alpha = 1.0f)
{
    if (!dc || !br || rect.right <= rect.left || rect.bottom <= rect.top) return;

    const float effAlpha = disabled ? alpha * 0.42f : alpha;
    const bool hov = hovered && !disabled;
    const bool prs = pressed && !disabled;
    D2D1_COLOR_F textColor = HexColor(0xF9F9FA, effAlpha);

    using enum ButtonVariant;
    switch (variant) {
    case Primary: {
        D2D1_COLOR_F bg = palette.accent;
        bg.a *= effAlpha * (prs ? 0.75f : (hov ? 0.88f : 1.0f));
        br->SetColor(bg);
        dc->FillRoundedRectangle(D2D1::RoundedRect(rect, cornerRadius, cornerRadius), br);
        textColor = HexColor(0x17191C, effAlpha);
        break;
    }
    case Secondary:
        br->SetColor(prs
            ? HexColor(0x25282B, effAlpha)
            : (hov ? HexColor(0x383D43, effAlpha) : HexColor(0x2C3035, effAlpha)));
        dc->FillRoundedRectangle(D2D1::RoundedRect(rect, cornerRadius, cornerRadius), br);
        br->SetColor(hov ? HexColor(0x9AA2AB, effAlpha) : HexColor(0x727C89, effAlpha));
        dc->DrawRoundedRectangle(D2D1::RoundedRect(rect, cornerRadius, cornerRadius), br, 1.0f);
        break;
    case Subtle:
        if (prs || hov) {
            br->SetColor(RgbaColor(255, 255, 255, (prs ? 0.14f : 0.08f) * effAlpha));
            dc->FillRoundedRectangle(D2D1::RoundedRect(rect, cornerRadius, cornerRadius), br);
            br->SetColor(RgbaColor(255, 255, 255, 0.12f * effAlpha));
            dc->DrawRoundedRectangle(D2D1::RoundedRect(rect, cornerRadius, cornerRadius), br, 1.0f);
        }
        textColor = (hov || prs) ? HexColor(0xF9F9FA, effAlpha) : HexColor(0xCFD1D4, effAlpha);
        break;
    }

    if (fmt && !label.empty()) {
        br->SetColor(textColor);
        dc->DrawText(label.data(), static_cast<UINT32>(label.size()), fmt, rect, br);
    }
}

[[nodiscard]] inline D2D1_RECT_F ComputeToggleRowSwitchRect(
    D2D1_RECT_F rowRect,
    float rightPadding = 10.0f)
{
    constexpr float kSwitchW = 44.0f;
    constexpr float kSwitchH = 22.0f;
    const float midY = (rowRect.top + rowRect.bottom) * 0.5f;
    const float right = rowRect.right - rightPadding;
    return D2D1::RectF(right - kSwitchW, midY - kSwitchH * 0.5f, right, midY + kSwitchH * 0.5f);
}

inline void DrawToggleRow(
    ID2D1DeviceContext* dc,
    ID2D1SolidColorBrush* br,
    IDWriteFactory* dw,
    IDWriteTextFormat* fmtTitle,
    IDWriteTextFormat* fmtBadge,
    D2D1_RECT_F rowRect,
    std::wstring_view title,
    std::wstring_view badgeText,
    double springVal,
    bool hovered,
    bool pressed,
    bool disabled,
    const AccentPalette& palette,
    float alpha = 1.0f,
    float padX = 10.0f)
{
    if (!dc || !br || rowRect.right <= rowRect.left || rowRect.bottom <= rowRect.top) return;

    const float effAlpha = disabled ? alpha * 0.42f : alpha;
    const bool hov = hovered && !disabled;
    const bool prs = pressed && !disabled;

    if (hov || prs) {
        br->SetColor(RgbaColor(255, 255, 255, (prs ? 0.08f : 0.045f) * alpha));
        dc->FillRoundedRectangle(D2D1::RoundedRect(rowRect, 8.0f, 8.0f), br);
    }

    const D2D1_RECT_F toggleRect = ComputeToggleRowSwitchRect(rowRect, padX);
    const float contentLeft = rowRect.left + padX;
    const float contentRight = std::max(contentLeft, toggleRect.left - 12.0f);
    const float availW = contentRight - contentLeft;
    const float midY = (rowRect.top + rowRect.bottom) * 0.5f;

    float badgeW = 0.0f;
    if (!badgeText.empty() && fmtBadge && dw) {
        badgeW = detail::MeasureTextViewWidth(dw, fmtBadge, badgeText) + 12.0f;
    }

    const float maxTitleW = (badgeW > 0.0f) ? std::max(0.0f, availW - badgeW - 8.0f) : availW;
    const float measuredTitleW = fmtTitle ? detail::MeasureTextViewWidth(dw, fmtTitle, title) : 0.0f;
    const float titleW = std::min(measuredTitleW, maxTitleW);

    if (fmtTitle && !title.empty() && maxTitleW > 0.0f) {
        const D2D1_RECT_F titleRect = D2D1::RectF(contentLeft, rowRect.top, contentLeft + maxTitleW, rowRect.bottom);
        br->SetColor(HexColor(0xF9F9FA, effAlpha));
        dc->DrawText(title.data(), static_cast<UINT32>(title.size()), fmtTitle, titleRect, br);
    }

    if (badgeW > 0.0f && fmtBadge && contentLeft + titleW + 8.0f + badgeW <= contentRight + 1.0f) {
        const float badgeL = contentLeft + titleW + 8.0f;
        const D2D1_RECT_F badgeRect = D2D1::RectF(badgeL, midY - 8.5f, badgeL + badgeW, midY + 8.5f);
        D2D1_COLOR_F bg = palette.accentSubtle;
        bg.a *= effAlpha;
        br->SetColor(bg);
        dc->FillRoundedRectangle(D2D1::RoundedRect(badgeRect, 4.0f, 4.0f), br);

        D2D1_COLOR_F border = palette.accentSubtleBorder;
        border.a *= effAlpha;
        br->SetColor(border);
        dc->DrawRoundedRectangle(D2D1::RoundedRect(badgeRect, 4.0f, 4.0f), br, 1.0f);

        D2D1_COLOR_F fg = palette.accent;
        fg.a *= effAlpha;
        br->SetColor(fg);
        dc->DrawText(badgeText.data(), static_cast<UINT32>(badgeText.size()), fmtBadge, badgeRect, br);
    }

    if (effAlpha >= 0.999f) {
        DrawToggleSwitch(dc, br, toggleRect, springVal, hov, prs);
    } else {
        detail::DrawDimmedToggleSwitch(dc, br, toggleRect, springVal, hov, prs, effAlpha);
    }
}

inline void DrawTextInputBox(
    ID2D1DeviceContext* dc,
    IDWriteFactory* dw,
    IDWriteTextFormat* fmt,
    ID2D1SolidColorBrush* br,
    const TextEditState& edit,
    D2D1_RECT_F boxRect,
    std::wstring_view displayText,
    std::wstring_view placeholder,
    bool hovered,
    bool disabled,
    const AccentPalette& palette,
    std::chrono::steady_clock::time_point now,
    float alpha = 1.0f,
    float padX = 10.0f)
{
    if (!dc || !br || boxRect.right <= boxRect.left || boxRect.bottom <= boxRect.top) return;

    const float effAlpha = disabled ? alpha * 0.42f : alpha;
    const bool active = edit.focused && !disabled;

    br->SetColor(active ? HexColor(0x22262B, effAlpha) : HexColor(0x1C1F22, effAlpha));
    dc->FillRoundedRectangle(D2D1::RoundedRect(boxRect, 7.0f, 7.0f), br);

    D2D1_COLOR_F borderCol = HexColor(0x727C89, 0.72f * effAlpha);
    float borderW = 1.0f;
    if (active) {
        borderCol = palette.accent;
        borderCol.a *= effAlpha;
        borderW = 1.2f;
    } else if (hovered && !disabled) {
        borderCol = palette.accent;
        borderCol.a = 0.65f * effAlpha;
    }
    br->SetColor(borderCol);
    dc->DrawRoundedRectangle(D2D1::RoundedRect(boxRect, 7.0f, 7.0f), br, borderW);

    if (!fmt) return;

    const D2D1_RECT_F clipRect = D2D1::RectF(
        boxRect.left + 1.5f, boxRect.top + 1.5f, boxRect.right - 1.5f, boxRect.bottom - 1.5f);
    dc->PushAxisAlignedClip(clipRect, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    const float innerLeft = boxRect.left + padX;
    const float innerRight = std::max(innerLeft, boxRect.right - padX);
    const float visibleW = innerRight - innerLeft;
    const float boxH = boxRect.bottom - boxRect.top;
    const float caretInsetY = std::clamp((boxH - 16.0f) * 0.5f, 4.0f, 8.0f);

    if (active) {
        const float textW = detail::MeasureTextViewWidth(dw, fmt, edit.text);
        float scrollX = 0.0f;
        if (dw && visibleW > 0.0f && textW > visibleW) {
            ComPtr<IDWriteTextLayout> layout;
            if (SUCCEEDED(dw->CreateTextLayout(
                    edit.text.c_str(),
                    static_cast<UINT32>(edit.text.size()),
                    fmt,
                    std::max(10000.0f, textW + 16.0f),
                    boxH,
                    &layout))) {
                DWRITE_HIT_TEST_METRICS metrics{};
                float caretX = 0.0f;
                float caretY = 0.0f;
                const UINT32 pos = static_cast<UINT32>(std::min(edit.caret, edit.text.size()));
                layout->HitTestTextPosition(pos, FALSE, &caretX, &caretY, &metrics);
                if (caretX > visibleW - 2.0f) {
                    scrollX = caretX - (visibleW - 2.0f);
                }
            }
        }

        const D2D1_RECT_F drawRect = D2D1::RectF(
            innerLeft - scrollX,
            boxRect.top,
            std::max(innerRight, innerLeft - scrollX + textW + 4.0f),
            boxRect.bottom);
        DrawTextEditContents(
            dc, dw, fmt, br, edit, edit.text, drawRect, palette.accent, effAlpha, now, caretInsetY);
    } else if (!displayText.empty()) {
        const D2D1_RECT_F textRect = D2D1::RectF(innerLeft, boxRect.top, innerRight, boxRect.bottom);
        br->SetColor(HexColor(0xF9F9FA, effAlpha));
        dc->DrawText(displayText.data(), static_cast<UINT32>(displayText.size()), fmt, textRect, br);
    } else if (!placeholder.empty()) {
        const D2D1_RECT_F textRect = D2D1::RectF(innerLeft, boxRect.top, innerRight, boxRect.bottom);
        br->SetColor(HexColor(0x7D8691, effAlpha));
        dc->DrawText(placeholder.data(), static_cast<UINT32>(placeholder.size()), fmt, textRect, br);
    }

    dc->PopAxisAlignedClip();
}

[[nodiscard]] inline bool HandleTextInputClipboard(
    HWND hwnd,
    WPARAM vk,
    bool ctrl,
    TextEditState& edit,
    bool& outChanged,
    size_t maxLen = 2048)
{
    outChanged = false;
    if (!ctrl) return false;

    if (vk == 'C' || vk == 'X') {
        if (edit.hasSelection) {
            const size_t s0 = std::min(edit.selAnchor, edit.caret);
            const size_t s1 = std::max(edit.selAnchor, edit.caret);
            if (s1 > s0) {
                const bool copied = detail::WriteClipboardUnicode(
                    hwnd, std::wstring_view(edit.text).substr(s0, s1 - s0));
                if (vk == 'X' && copied) {
                    edit.DeleteSelection();
                    edit.blinkOrigin = std::chrono::steady_clock::now();
                    outChanged = true;
                }
            }
        }
        return true;
    }

    if (vk == 'V') {
        std::wstring pasted;
        if (detail::ReadClipboardUnicodeSingleLine(hwnd, pasted)) {
            if (edit.hasSelection) {
                edit.DeleteSelection();
                outChanged = true;
            }
            if (!pasted.empty() && edit.text.size() < maxLen) {
                const size_t remaining = maxLen - edit.text.size();
                if (pasted.size() > remaining) {
                    pasted.resize(remaining);
                }
                edit.text.insert(edit.caret, pasted);
                edit.caret += pasted.size();
                outChanged = true;
            }
            edit.blinkOrigin = std::chrono::steady_clock::now();
        }
        return true;
    }

    return false;
}

inline void DrawScrollTrack(
    ID2D1DeviceContext* dc,
    ID2D1SolidColorBrush* br,
    D2D1_RECT_F viewportRect,
    float contentHeight,
    float scrollOffset,
    bool hovered = false,
    bool dragging = false,
    float alpha = 1.0f,
    float thumbWidth = 4.0f,
    float rightInset = 3.0f,
    float verticalInset = 4.0f)
{
    if (!dc || !br) return;
    const float viewH = viewportRect.bottom - viewportRect.top;
    if (viewH <= 0.0f || contentHeight <= viewH + 0.5f) return;

    const float trackTop = viewportRect.top + verticalInset;
    const float trackBottom = viewportRect.bottom - verticalInset;
    const float trackH = trackBottom - trackTop;
    if (trackH <= 0.0f) return;

    const float maxScroll = contentHeight - viewH;
    const float clampedScroll = std::clamp(scrollOffset, 0.0f, maxScroll);
    const float thumbH = std::clamp(trackH * (viewH / contentHeight), 20.0f, trackH);
    const float thumbY = trackTop + (trackH - thumbH) * (clampedScroll / maxScroll);
    const float thumbR = viewportRect.right - rightInset;
    const float thumbL = thumbR - thumbWidth;
    const float radius = thumbWidth * 0.5f;

    if (hovered || dragging) {
        br->SetColor(RgbaColor(255, 255, 255, 0.05f * alpha));
        dc->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(thumbL, trackTop, thumbR, trackBottom), radius, radius),
            br);
    }

    const float thumbAlpha = dragging ? 0.52f : (hovered ? 0.36f : 0.22f);
    br->SetColor(RgbaColor(255, 255, 255, thumbAlpha * alpha));
    dc->FillRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(thumbL, thumbY, thumbR, thumbY + thumbH), radius, radius),
        br);
}

inline void DrawCompactToggleSwitch(
    ID2D1DeviceContext* dc,
    ID2D1SolidColorBrush* br,
    D2D1_RECT_F rect,
    double springVal,
    bool hovered,
    bool pressed,
    float alpha = 1.0f)
{
    if (!dc || !br || rect.right <= rect.left || rect.bottom <= rect.top) return;
    const float h = rect.bottom - rect.top;
    const float w = rect.right - rect.left;
    const float radius = h * 0.5f;
    const float t = static_cast<float>(std::clamp(springVal, 0.0, 1.0));
    const float effAlpha = (hovered ? 0.88f : 1.0f) * alpha;

    if (t < 0.99f) {
        br->SetColor(RgbaColor(179, 182, 186, (1.0f - t) * effAlpha));
        dc->DrawRoundedRectangle(
            D2D1::RoundedRect(
                D2D1::RectF(rect.left + 1.0f, rect.top + 1.0f, rect.right - 1.0f, rect.bottom - 1.0f),
                std::max(1.0f, radius - 1.0f),
                std::max(1.0f, radius - 1.0f)),
            br,
            1.7f);
    }
    if (t > 0.01f) {
        br->SetColor(RgbaColor(249, 249, 250, t * effAlpha));
        dc->FillRoundedRectangle(D2D1::RoundedRect(rect, radius, radius), br);
    }

    const float pad = radius;
    const float travel = std::max(0.0f, w - pad * 2.0f);
    const float thumbCx = rect.left + pad + t * travel;
    const float thumbCy = (rect.top + rect.bottom) * 0.5f;
    const float thumbR = (pressed ? 0.30f : 0.265f) * h;
    br->SetColor(LerpColor(HexColor(0xB3B6BA, effAlpha), HexColor(0x292D31, effAlpha), t));
    dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(thumbCx, thumbCy), thumbR, thumbR), br);
}

inline void DrawCompactToggleRow(
    ID2D1DeviceContext* dc,
    ID2D1SolidColorBrush* br,
    IDWriteFactory* dw,
    IDWriteTextFormat* fmtTitle,
    IDWriteTextFormat* fmtBadge,
    D2D1_RECT_F rowRect,
    std::wstring_view title,
    std::wstring_view badgeText,
    double springVal,
    bool hovered,
    bool pressed,
    bool disabled,
    const AccentPalette& palette,
    float alpha = 1.0f,
    float padX = 6.0f)
{
    if (!dc || !br || rowRect.right <= rowRect.left || rowRect.bottom <= rowRect.top) return;

    const float effAlpha = disabled ? alpha * 0.42f : alpha;
    const bool hov = hovered && !disabled;
    const bool prs = pressed && !disabled;

    if (hov || prs) {
        br->SetColor(RgbaColor(255, 255, 255, (prs ? 0.08f : 0.045f) * alpha));
        dc->FillRoundedRectangle(D2D1::RoundedRect(rowRect, 7.0f, 7.0f), br);
    }

    constexpr float kSwitchW = 34.0f;
    constexpr float kSwitchH = 18.0f;
    const float midY = (rowRect.top + rowRect.bottom) * 0.5f;
    const D2D1_RECT_F swRect = D2D1::RectF(
        rowRect.right - padX - kSwitchW,
        midY - kSwitchH * 0.5f,
        rowRect.right - padX,
        midY + kSwitchH * 0.5f);

    const float contentLeft = rowRect.left + padX;
    const float contentRight = std::max(contentLeft, swRect.left - 6.0f);
    const float availW = contentRight - contentLeft;

    float badgeW = 0.0f;
    if (!badgeText.empty() && fmtBadge && dw) {
        badgeW = detail::MeasureTextViewWidth(dw, fmtBadge, badgeText) + 10.0f;
    }

    const float maxTitleW = (badgeW > 0.0f) ? std::max(0.0f, availW - badgeW - 5.0f) : availW;
    const float measuredTitleW = fmtTitle ? detail::MeasureTextViewWidth(dw, fmtTitle, title) : 0.0f;
    const float titleW = std::min(measuredTitleW, maxTitleW);

    if (fmtTitle && !title.empty() && maxTitleW > 0.0f) {
        const D2D1_RECT_F titleRect = D2D1::RectF(contentLeft, rowRect.top, contentLeft + maxTitleW, rowRect.bottom);
        br->SetColor(HexColor(0xF9F9FA, effAlpha));
        dc->DrawText(title.data(), static_cast<UINT32>(title.size()), fmtTitle, titleRect, br);
    }

    if (badgeW > 0.0f && fmtBadge && contentLeft + titleW + 5.0f + badgeW <= contentRight + 1.0f) {
        const float badgeL = contentLeft + titleW + 5.0f;
        const D2D1_RECT_F badgeRect = D2D1::RectF(badgeL, midY - 7.5f, badgeL + badgeW, midY + 7.5f);
        D2D1_COLOR_F bg = palette.accentSubtle;
        bg.a *= effAlpha;
        br->SetColor(bg);
        dc->FillRoundedRectangle(D2D1::RoundedRect(badgeRect, 4.0f, 4.0f), br);

        D2D1_COLOR_F border = palette.accentSubtleBorder;
        border.a *= effAlpha;
        br->SetColor(border);
        dc->DrawRoundedRectangle(D2D1::RoundedRect(badgeRect, 4.0f, 4.0f), br, 1.0f);

        D2D1_COLOR_F fg = palette.accent;
        fg.a *= effAlpha;
        br->SetColor(fg);
        dc->DrawText(badgeText.data(), static_cast<UINT32>(badgeText.size()), fmtBadge, badgeRect, br);
    }

    DrawCompactToggleSwitch(dc, br, swRect, springVal, hov, prs, effAlpha);
}

[[nodiscard]] inline float MeasureStatusTagPillWidth(
    IDWriteFactory* dw,
    IDWriteTextFormat* fmt,
    std::wstring_view label)
{
    return 30.0f + detail::MeasureTextViewWidth(dw, fmt, label);
}

// Calm multi-toggle pill tag: quiet dark fill + small accent dot when ON (avoids accent border glare).
inline void DrawStatusTagPill(
    ID2D1DeviceContext* dc,
    ID2D1SolidColorBrush* br,
    IDWriteTextFormat* fmt,
    D2D1_RECT_F rect,
    std::wstring_view label,
    bool active,
    bool hovered,
    bool pressed,
    bool disabled,
    const AccentPalette& palette,
    float alpha = 1.0f)
{
    if (!dc || !br || rect.right <= rect.left || rect.bottom <= rect.top) return;

    const float effAlpha = disabled ? alpha * 0.42f : alpha;
    const bool hov = hovered && !disabled;
    const bool prs = pressed && !disabled;

    const float fillAlpha = active
        ? (prs ? 0.13f : (hov ? 0.10f : 0.068f))
        : (prs ? 0.08f : (hov ? 0.05f : 0.018f));
    const float borderAlpha = active
        ? (hov ? 0.22f : 0.12f)
        : (hov ? 0.14f : 0.06f);

    br->SetColor(RgbaColor(255, 255, 255, fillAlpha * effAlpha));
    dc->FillRoundedRectangle(D2D1::RoundedRect(rect, 7.0f, 7.0f), br);
    br->SetColor(RgbaColor(255, 255, 255, borderAlpha * effAlpha));
    dc->DrawRoundedRectangle(D2D1::RoundedRect(rect, 7.0f, 7.0f), br, 1.0f);

    const float midY = (rect.top + rect.bottom) * 0.5f;
    const D2D1_POINT_2F dotPt = D2D1::Point2F(rect.left + 12.0f, midY);
    if (active) {
        D2D1_COLOR_F dotCol = palette.accent;
        dotCol.a *= effAlpha;
        br->SetColor(dotCol);
        dc->FillEllipse(D2D1::Ellipse(dotPt, 3.0f, 3.0f), br);
    } else {
        br->SetColor(HexColor(0x6E7681, effAlpha));
        dc->DrawEllipse(D2D1::Ellipse(dotPt, 2.7f, 2.7f), br, 1.2f);
    }

    if (fmt && !label.empty()) {
        const D2D1_RECT_F textR = D2D1::RectF(rect.left + 20.0f, rect.top, rect.right - 8.0f, rect.bottom);
        br->SetColor(active ? HexColor(0xECEEEF, effAlpha) : HexColor(0x6E7681, effAlpha));
        dc->DrawText(label.data(), static_cast<UINT32>(label.size()), fmt, textR, br);
    }
}

inline void DrawCompactStatusRow(
    ID2D1DeviceContext* dc,
    ID2D1SolidColorBrush* br,
    IDWriteFactory* dw,
    IDWriteTextFormat* fmtTitle,
    IDWriteTextFormat* fmtVersion,
    IDWriteTextFormat* fmtMeta,
    IDWriteTextFormat* fmtBtn,
    D2D1_RECT_F rowRect,
    D2D1_RECT_F btnRect,
    StatusTone tone,
    std::wstring_view title,
    std::wstring_view versionText,
    std::wstring_view metaText,
    std::wstring_view btnLabel,
    bool btnHovered,
    bool btnPressed,
    bool btnDisabled,
    const AccentPalette& palette,
    float alpha = 1.0f,
    float padX = 14.0f)
{
    if (!dc || !br || rowRect.right <= rowRect.left || rowRect.bottom <= rowRect.top) return;

    const float midY = (rowRect.top + rowRect.bottom) * 0.5f;
    D2D1_COLOR_F toneCol = GetStatusToneColor(tone);
    toneCol.a *= alpha;
    br->SetColor(toneCol);
    dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(rowRect.left + padX + 3.0f, midY), 3.0f, 3.0f), br);

    float x = rowRect.left + padX + 13.0f;
    const float maxRight = std::max(x, btnRect.left - 8.0f);

    if (fmtTitle && !title.empty()) {
        const float w = detail::MeasureTextViewWidth(dw, fmtTitle, title);
        const float drawW = std::min(w, std::max(0.0f, maxRight - x));
        br->SetColor(HexColor(0xF9F9FA, alpha));
        dc->DrawText(
            title.data(), static_cast<UINT32>(title.size()), fmtTitle,
            D2D1::RectF(x, rowRect.top, std::min(maxRight, x + drawW + 2.0f), rowRect.bottom),
            br, D2D1_DRAW_TEXT_OPTIONS_CLIP);
        x += drawW + 8.0f;
    }

    if (fmtVersion && !versionText.empty() && x < maxRight) {
        const float w = detail::MeasureTextViewWidth(dw, fmtVersion, versionText);
        const float drawW = std::min(w, std::max(0.0f, maxRight - x));
        const D2D1_COLOR_F verCol = (tone == StatusTone::Success)
            ? toneCol
            : HexColor(0xCFD1D4, alpha);
        br->SetColor(verCol);
        dc->DrawText(
            versionText.data(), static_cast<UINT32>(versionText.size()), fmtVersion,
            D2D1::RectF(x, rowRect.top, std::min(maxRight, x + drawW + 2.0f), rowRect.bottom),
            br, D2D1_DRAW_TEXT_OPTIONS_CLIP);
        x += drawW + 8.0f;
    }

    if (fmtMeta && !metaText.empty() && x < maxRight - 8.0f) {
        br->SetColor(HexColor(0x8D96A0, alpha));
        dc->DrawText(
            metaText.data(), static_cast<UINT32>(metaText.size()), fmtMeta,
            D2D1::RectF(x, rowRect.top, maxRight, rowRect.bottom),
            br, D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }

    if (!btnLabel.empty() && btnRect.right > btnRect.left) {
        DrawButton(
            dc, br, fmtBtn, btnRect, btnLabel,
            ButtonVariant::Secondary, btnHovered, btnPressed, btnDisabled, palette, 6.0f, alpha);
    }
}

inline void DrawStepperControl(
    ID2D1DeviceContext* dc,
    ID2D1SolidColorBrush* br,
    IDWriteTextFormat* fmtValue,
    IDWriteTextFormat* fmtBtn,
    D2D1_RECT_F boxRect,
    D2D1_RECT_F minusRect,
    D2D1_RECT_F plusRect,
    std::wstring_view valueText,
    bool hoverMinus,
    bool pressMinus,
    bool hoverPlus,
    bool pressPlus,
    bool disabled,
    float alpha = 1.0f)
{
    if (!dc || !br || boxRect.right <= boxRect.left || boxRect.bottom <= boxRect.top) return;

    const float effAlpha = disabled ? alpha * 0.42f : alpha;
    br->SetColor(HexColor(0x1C1F22, effAlpha));
    dc->FillRoundedRectangle(D2D1::RoundedRect(boxRect, 7.0f, 7.0f), br);
    br->SetColor(HexColor(0x727C89, 0.72f * effAlpha));
    dc->DrawRoundedRectangle(D2D1::RoundedRect(boxRect, 7.0f, 7.0f), br, 1.0f);

    auto drawSide = [&](D2D1_RECT_F r, std::wstring_view sym, bool hov, bool prs) {
        if (!disabled && (hov || prs)) {
            br->SetColor(RgbaColor(255, 255, 255, (prs ? 0.16f : 0.09f) * alpha));
            dc->FillRoundedRectangle(D2D1::RoundedRect(r, 5.0f, 5.0f), br);
        }
        if (fmtBtn) {
            br->SetColor((!disabled && (hov || prs)) ? HexColor(0xF9F9FA, effAlpha) : HexColor(0xCFD1D4, effAlpha));
            dc->DrawText(sym.data(), static_cast<UINT32>(sym.size()), fmtBtn, r, br);
        }
    };

    drawSide(minusRect, L"\u2212", hoverMinus, pressMinus);
    drawSide(plusRect, L"+", hoverPlus, pressPlus);

    // Subtle internal separators
    br->SetColor(RgbaColor(255, 255, 255, 0.08f * effAlpha));
    dc->DrawLine(D2D1::Point2F(minusRect.right, boxRect.top + 4.0f), D2D1::Point2F(minusRect.right, boxRect.bottom - 4.0f), br, 1.0f);
    dc->DrawLine(D2D1::Point2F(plusRect.left, boxRect.top + 4.0f), D2D1::Point2F(plusRect.left, boxRect.bottom - 4.0f), br, 1.0f);

    if (fmtValue && !valueText.empty()) {
        const D2D1_RECT_F valR = D2D1::RectF(minusRect.right + 2.0f, boxRect.top, plusRect.left - 2.0f, boxRect.bottom);
        br->SetColor(HexColor(0xF9F9FA, effAlpha));
        dc->DrawText(valueText.data(), static_cast<UINT32>(valueText.size()), fmtValue, valR, br);
    }
}

inline void DrawDropdownTrigger(
    ID2D1DeviceContext* dc,
    ID2D1SolidColorBrush* br,
    IDWriteTextFormat* fmtLabel,
    ID2D1StrokeStyle* roundStroke,
    D2D1_RECT_F boxRect,
    std::wstring_view selectedLabel,
    bool open,
    bool hovered,
    bool disabled,
    const AccentPalette& palette,
    float alpha = 1.0f)
{
    if (!dc || !br || boxRect.right <= boxRect.left || boxRect.bottom <= boxRect.top) return;

    const float effAlpha = disabled ? alpha * 0.42f : alpha;
    br->SetColor(open ? HexColor(0x22262B, effAlpha) : HexColor(0x1C1F22, effAlpha));
    dc->FillRoundedRectangle(D2D1::RoundedRect(boxRect, 7.0f, 7.0f), br);

    D2D1_COLOR_F borderCol = HexColor(0x727C89, 0.72f * effAlpha);
    float borderW = 1.0f;
    if (open && !disabled) {
        borderCol = palette.accent;
        borderCol.a *= effAlpha;
        borderW = 1.2f;
    } else if (hovered && !disabled) {
        borderCol = palette.accent;
        borderCol.a = 0.65f * effAlpha;
    }
    br->SetColor(borderCol);
    dc->DrawRoundedRectangle(D2D1::RoundedRect(boxRect, 7.0f, 7.0f), br, borderW);

    if (fmtLabel && !selectedLabel.empty()) {
        const D2D1_RECT_F textR = D2D1::RectF(boxRect.left + 10.0f, boxRect.top, boxRect.right - 26.0f, boxRect.bottom);
        br->SetColor(HexColor(0xF9F9FA, effAlpha));
        dc->DrawText(selectedLabel.data(), static_cast<UINT32>(selectedLabel.size()), fmtLabel, textR, br);
    }

    // Chevron vector on right
    const float cx = boxRect.right - 14.0f;
    const float cy = (boxRect.top + boxRect.bottom) * 0.5f;
    const float dy = open ? -2.2f : 2.2f;
    br->SetColor(open ? palette.accent : HexColor(0x9AA2AB, effAlpha));
    dc->DrawLine(D2D1::Point2F(cx - 4.0f, cy - dy), D2D1::Point2F(cx, cy + dy), br, 1.4f, roundStroke);
    dc->DrawLine(D2D1::Point2F(cx, cy + dy), D2D1::Point2F(cx + 4.0f, cy - dy), br, 1.4f, roundStroke);
}

inline void DrawDropdownPopup(
    ID2D1DeviceContext* dc,
    ID2D1SolidColorBrush* br,
    IDWriteTextFormat* fmtItem,
    ID2D1StrokeStyle* roundStroke,
    D2D1_RECT_F popupRect,
    std::span<const std::wstring_view> labels,
    int selectedIndex,
    int hoveredIndex,
    const AccentPalette& palette,
    float itemHeight = 28.0f,
    float pad = 4.0f)
{
    if (!dc || !br || labels.empty()) return;

    const D2D1_RECT_F shadowR = D2D1::RectF(popupRect.left - 1.5f, popupRect.top + 1.0f, popupRect.right + 1.5f, popupRect.bottom + 3.5f);
    br->SetColor(RgbaColor(0, 0, 0, 0.48f));
    dc->FillRoundedRectangle(D2D1::RoundedRect(shadowR, 10.5f, 10.5f), br);

    br->SetColor(HexColor(0x1B1E22));
    dc->FillRoundedRectangle(D2D1::RoundedRect(popupRect, 9.0f, 9.0f), br);
    br->SetColor(HexColor(0x727C89));
    dc->DrawRoundedRectangle(D2D1::RoundedRect(popupRect, 9.0f, 9.0f), br, 1.0f);

    for (size_t i = 0; i < labels.size(); ++i) {
        const int idx = static_cast<int>(i);
        const float y0 = popupRect.top + pad + static_cast<float>(i) * itemHeight;
        const D2D1_RECT_F itemR = D2D1::RectF(popupRect.left + pad, y0, popupRect.right - pad, y0 + itemHeight);
        const bool isSel = (idx == selectedIndex);
        const bool isHov = (idx == hoveredIndex);

        if (isHov) {
            br->SetColor(RgbaColor(255, 255, 255, 0.10f));
            dc->FillRoundedRectangle(D2D1::RoundedRect(itemR, 6.0f, 6.0f), br);
        } else if (isSel) {
            br->SetColor(palette.accentSubtle);
            dc->FillRoundedRectangle(D2D1::RoundedRect(itemR, 6.0f, 6.0f), br);
        }

        if (fmtItem && !labels[i].empty()) {
            const D2D1_RECT_F textR = D2D1::RectF(itemR.left + 8.0f, itemR.top, itemR.right - 22.0f, itemR.bottom);
            br->SetColor(isSel ? palette.accent : HexColor(0xF9F9FA));
            dc->DrawText(labels[i].data(), static_cast<UINT32>(labels[i].size()), fmtItem, textR, br);
        }

        if (isSel) {
            const float cx = itemR.right - 13.0f;
            const float cy = (itemR.top + itemR.bottom) * 0.5f;
            br->SetColor(palette.accent);
            dc->DrawLine(D2D1::Point2F(cx - 4.0f, cy), D2D1::Point2F(cx - 1.2f, cy + 3.0f), br, 1.6f, roundStroke);
            dc->DrawLine(D2D1::Point2F(cx - 1.2f, cy + 3.0f), D2D1::Point2F(cx + 4.0f, cy - 3.0f), br, 1.6f, roundStroke);
        }
    }
}

} // namespace D2dUI
