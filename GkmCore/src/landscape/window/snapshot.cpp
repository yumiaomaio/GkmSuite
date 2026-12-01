/**
 * @file snapshot.cpp
 * @brief Window state snapshot and restoration utility for landscape window toggling.
 *
 * Problem: Toggling forced landscape corrupts window styles and original windowed geometry.
 * Fix: Saves Win32 window styles, positions, and client rects prior to transition and cleanly restores them.
 */

#include "landscape/window/snapshot.hpp"
#include "core/util/log.hpp"
#include "core/util/platform.hpp"

namespace Window {

namespace {

constexpr bool kLog = true;
constexpr float kNaturalAspect = 16.0f / 9.0f;
constexpr float kAspectTolerance = 0.45f;

} // namespace

bool Snapshot::IsPortraitAspect(const RECT& rect) {
    RectSize windowSize = GetRectSize(rect);
    if (windowSize.width <= 0 || windowSize.height <= 0) return false;

    float ratio = static_cast<float>(windowSize.height) / windowSize.width;
    return ratio > kNaturalAspect - kAspectTolerance && ratio < kNaturalAspect + kAspectTolerance;
}

void Snapshot::capture() {
    if (has_) return;

    style_ = GetWindowLongPtrW(GetHWnd(), GWL_STYLE);
    exStyle_ = GetWindowLongPtrW(GetHWnd(), GWL_EXSTYLE);
    GetWindowRect(GetHWnd(), &rect_);
    GetClientRect(GetHWnd(), &clientRect_);
    has_ = true;

    log_write<kLog>(L"[wnd] Snapshot taken.\n");
}

Snapshot::Validate Snapshot::revalidate() {
    if (!has_) return Validate::Blocked;
    if (IsPortraitAspect(rect_)) return Validate::Ok;

    LONG_PTR curStyle = GetWindowLongPtrW(GetHWnd(), GWL_STYLE);
    LONG_PTR curExStyle = GetWindowLongPtrW(GetHWnd(), GWL_EXSTYLE);
    RECT curRect;
    if (GetWindowRect(GetHWnd(), &curRect) && IsPortraitAspect(curRect)) {
        style_ = curStyle;
        exStyle_ = curExStyle;
        rect_ = curRect;
        GetClientRect(GetHWnd(), &clientRect_);
        log_write<kLog>(L"[wnd] Snapshot re-captured at F12.\n");
        return Validate::Recaptured;
    }

    log_write<kLog>(L"[wnd] F12 blocked: snapshot and current window are not portrait.\n");
    return Validate::Blocked;
}

RectSize Snapshot::restore(bool liveSwap) {
    SetWindowLongPtrW(GetHWnd(), GWL_STYLE, style_);
    SetWindowLongPtrW(GetHWnd(), GWL_EXSTYLE, exStyle_);

    RectSize windowSize = GetRectSize(rect_);
    RectSize clientSize = GetRectSize(clientRect_);

    if (liveSwap && windowSize.width < windowSize.height) {
        RectSize border = {windowSize.width - clientSize.width, windowSize.height - clientSize.height};
        std::swap(clientSize.width, clientSize.height);
        windowSize = {clientSize.width + border.width, clientSize.height + border.height};
    }

    SetWindowPos(
        GetHWnd(), nullptr, rect_.left, rect_.top, windowSize.width, windowSize.height,
        SWP_FRAMECHANGED | SWP_NOACTIVATE
    );

    log_write<kLog>(L"[wnd] restore -> {}x{}\n", windowSize.width, windowSize.height);

    return clientSize;
}

} // namespace Window
