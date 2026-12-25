/**
 * @file overlay_window.cpp
 * @brief Non-activating WARP + Direct2D layered floating overlay window with dynamic click-through.
 *
 * Key Mechanisms:
 * - GPU-Isolated Rasterization: Renders via D2D1.1 backed by D3D11 WARP into a 32-bit
 *   premultiplied DIB updated with UpdateLayeredWindow, eliminating hardware 3D queue
 *   contention when the game saturates the GPU.
 * - Unowned Overlay Isolation: Created without a cross-thread Win32 owner so UI thread
 *   input, timers, and Z-order updates never stall on the game's main message loop.
 * - Dynamic Click-Through: Toggles WS_EX_TRANSPARENT from hit rectangles and polls cursor entry
 *   at 16ms when transparent, allowing clicks outside the HUD bar/flyouts to reach the game.
 * - Focus Discipline: Stays WS_EX_NOACTIVATE by default and temporarily allows activation only
 *   while editing inline numeric inputs.
 */

#include "view/common/overlay_window.hpp"
#include "core/util/platform.hpp"

#include <windowsx.h>
#include <imm.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

#pragma comment(lib, "dwrite.lib")

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

namespace D2dUI {
namespace {

// ==================== Constants & Types ====================
constexpr UINT_PTR kAnimTimerId = 1;
constexpr UINT_PTR kHitPollTimerId = 2;
constexpr UINT_PTR kDeferredRenderTimerId = 3;
constexpr UINT_PTR kDragFlushTimerId = 4;
constexpr UINT kAnimIntervalMs = 8;
constexpr UINT kHitPollIntervalMs = 16;
constexpr UINT kMinFrameIntervalMs = 8;
constexpr UINT kMsgRender = WM_APP + 50;

int DipToPx(float dip, UINT dpi) {
    return static_cast<int>(std::lround(dip * (static_cast<float>(dpi) / 96.0f)));
}

} // namespace

// ==================== Implementation & Slices ====================

DCompHudWindow::~DCompHudWindow() {
    Destroy();
}

bool DCompHudWindow::Create(
    HWND hostWindow,
    const wchar_t* className,
    const wchar_t* title,
    int widthDip,
    int heightDip,
    int bottomOffsetDip,
    bool noActivate)
{
    if (hwnd_) return true;

    host_ = hostWindow;
    widthDip_ = std::max(1, widthDip);
    heightDip_ = std::max(1, heightDip);
    bottomOffsetDip_ = bottomOffsetDip;
    noActivate_ = noActivate;

    HINSTANCE modInst = moduleHandle ? moduleHandle : GetModuleHandleW(nullptr);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &DCompHudWindow::StaticWndProc;
    wc.hInstance = modInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = className;
    RegisterClassExW(&wc);

    const DWORD exStyle = WS_EX_TOOLWINDOW | WS_EX_LAYERED | (noActivate_ ? WS_EX_NOACTIVATE : 0);
    hwnd_ = CreateWindowExW(
        exStyle,
        className,
        title,
        WS_POPUP,
        0, 0, widthDip_, heightDip_,
        nullptr,
        nullptr,
        modInst,
        this);
    if (!hwnd_) return false;
    ImmAssociateContext(hwnd_, nullptr);

    const UINT windowDpi = GetDpiForWindow(hwnd_);
    dpi_ = windowDpi > 0 ? windowDpi : 96;
    widthPx_ = std::max(1, MulDiv(widthDip_, static_cast<int>(dpi_), 96));
    heightPx_ = std::max(1, MulDiv(heightDip_, static_cast<int>(dpi_), 96));
    SetWindowPos(hwnd_, nullptr, 0, 0, widthPx_, heightPx_, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);

    if (!InitPipeline()) {
        Destroy();
        return false;
    }

    Reanchor(true);
    return true;
}

void DCompHudWindow::Destroy() {
    if (animWaitTimer_) {
        CancelWaitableTimer(animWaitTimer_);
        CloseHandle(animWaitTimer_);
        animWaitTimer_ = nullptr;
    }
    if (hwnd_) {
        if (animTimerActive_) {
            KillTimer(hwnd_, kAnimTimerId);
            animTimerActive_ = false;
        }
        if (deferredRenderTimerActive_) {
            KillTimer(hwnd_, kDeferredRenderTimerId);
            deferredRenderTimerActive_ = false;
        }
        if (dragFlushTimerActive_) {
            KillTimer(hwnd_, kDragFlushTimerId);
            dragFlushTimerActive_ = false;
        }
        if (hitPollActive_) {
            KillTimer(hwnd_, kHitPollTimerId);
            hitPollActive_ = false;
        }
        if (GetCapture() == hwnd_) {
            ReleaseCapture();
        }
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }

    ReleaseSurface();
    hitRectsDip_.clear();
    hitRectsPx_.clear();
    if (memDc_) {
        DeleteDC(memDc_);
        memDc_ = nullptr;
    }

    d2dCtx_.Reset();
    d2dDevice_.Reset();
    d2dFactory_.Reset();
    dxgi_.Reset();
    d3dCtx_.Reset();
    d3d_.Reset();
    dwrite_.Reset();
    visible_ = false;
}

bool DCompHudWindow::InitPipeline() {
    // WARP keeps HUD rasterization off the game's overloaded hardware 3D queue.
    HRESULT hr = D3D11CreateDevice(
        nullptr, D3D_DRIVER_TYPE_WARP, nullptr,
        D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
        D3D11_SDK_VERSION, &d3d_, nullptr, &d3dCtx_);
    if (FAILED(hr)) {
        hr = D3D11CreateDevice(
            nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
            D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
            D3D11_SDK_VERSION, &d3d_, nullptr, &d3dCtx_);
    }
    if (FAILED(hr)) return false;
    if (FAILED(d3d_.As(&dxgi_))) return false;

    animWaitTimer_ = CreateWaitableTimerExW(
        nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    if (!animWaitTimer_) {
        animWaitTimer_ = CreateWaitableTimerW(nullptr, FALSE, nullptr);
    }

    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, IID_PPV_ARGS(&d2dFactory_)))) {
        return false;
    }
    if (FAILED(d2dFactory_->CreateDevice(dxgi_.Get(), &d2dDevice_))) {
        return false;
    }
    if (FAILED(d2dDevice_->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &d2dCtx_))) {
        return false;
    }
    if (FAILED(DWriteCreateFactory(
            DWRITE_FACTORY_TYPE_SHARED,
            __uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown**>(dwrite_.GetAddressOf())))) {
        return false;
    }

    d2dCtx_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    d2dCtx_->SetDpi(static_cast<float>(dpi_), static_cast<float>(dpi_));

    memDc_ = CreateCompatibleDC(nullptr);
    if (!memDc_) return false;

    return EnsureSurface();
}

void DCompHudWindow::ReleaseSurface() {
    if (d2dCtx_) {
        d2dCtx_->SetTarget(nullptr);
    }
    targetBmp_.Reset();
    stageTex_.Reset();
    rtTex_.Reset();
    if (dib_) {
        if (memDc_ && oldBmp_) {
            SelectObject(memDc_, oldBmp_);
            oldBmp_ = nullptr;
        }
        DeleteObject(dib_);
        dib_ = nullptr;
        dibBits_ = nullptr;
    }
    surfaceW_ = 0;
    surfaceH_ = 0;
}

bool DCompHudWindow::EnsureSurface() {
    if (!d3d_ || !d2dCtx_ || !memDc_ || widthPx_ <= 0 || heightPx_ <= 0) return false;
    if (surfaceW_ == widthPx_ && surfaceH_ == heightPx_ &&
        rtTex_ && stageTex_ && targetBmp_ && dib_ && dibBits_) {
        return true;
    }

    ReleaseSurface();

    D3D11_TEXTURE2D_DESC td{};
    td.Width = static_cast<UINT>(widthPx_);
    td.Height = static_cast<UINT>(heightPx_);
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET;
    if (FAILED(d3d_->CreateTexture2D(&td, nullptr, &rtTex_))) {
        ReleaseSurface();
        return false;
    }

    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(d3d_->CreateTexture2D(&td, nullptr, &stageTex_))) {
        ReleaseSurface();
        return false;
    }

    ComPtr<IDXGISurface> rtSurf;
    if (FAILED(rtTex_.As(&rtSurf))) {
        ReleaseSurface();
        return false;
    }

    D2D1_BITMAP_PROPERTIES1 bp{};
    bp.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
    bp.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
    bp.dpiX = static_cast<float>(dpi_);
    bp.dpiY = static_cast<float>(dpi_);
    bp.bitmapOptions = D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW;
    if (FAILED(d2dCtx_->CreateBitmapFromDxgiSurface(rtSurf.Get(), &bp, &targetBmp_))) {
        ReleaseSurface();
        return false;
    }

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = widthPx_;
    bmi.bmiHeader.biHeight = -heightPx_;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    dib_ = CreateDIBSection(memDc_, &bmi, DIB_RGB_COLORS, &dibBits_, nullptr, 0);
    if (!dib_ || !dibBits_) {
        ReleaseSurface();
        return false;
    }
    oldBmp_ = SelectObject(memDc_, dib_);

    d2dCtx_->SetTarget(targetBmp_.Get());
    d2dCtx_->SetDpi(static_cast<float>(dpi_), static_cast<float>(dpi_));
    surfaceW_ = widthPx_;
    surfaceH_ = heightPx_;
    return true;
}

void DCompHudWindow::Show() {
    if (!hwnd_ || visible_) return;
    visible_ = true;

    if (!hasCustomPosition_) {
        Reanchor(true);
    } else {
        EnsureVisibleOnScreen();
    }
    SyncDpi(true);

    Render();

    const bool fg = IsAppForeground() && (!host_ || !IsWindow(host_) || !IsIconic(host_));
    const HWND zInsert = fg ? HWND_TOPMOST : HWND_NOTOPMOST;
    SetWindowPos(
        hwnd_,
        zInsert,
        0, 0, 0, 0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW | SWP_NOACTIVATE);

    UpdateClickThroughAtCursor();
}

void DCompHudWindow::Hide() {
    if (!hwnd_ || !visible_) return;
    visible_ = false;
    isDragging_ = false;

    if (tempActivatable_) {
        SetTemporaryActivatable(false);
    } else if (!noActivate_) {
        const HWND fg = GetForegroundWindow();
        HWND gameHwnd = (host_ && IsWindow(host_)) ? host_ : GetHWnd();
        if ((fg == hwnd_ || (fg && IsChild(hwnd_, fg))) && gameHwnd && IsWindow(gameHwnd)) {
            SetForegroundWindow(gameHwnd);
        }
    }
    selfDeactivating_ = false;
    if (animWaitTimer_ && animTimerActive_) {
        CancelWaitableTimer(animWaitTimer_);
    }
    if (animTimerActive_) {
        if (!animWaitTimer_) {
            KillTimer(hwnd_, kAnimTimerId);
        }
        animTimerActive_ = false;
    }
    SetClickThrough(false);
    if (deferredRenderTimerActive_) {
        KillTimer(hwnd_, kDeferredRenderTimerId);
        deferredRenderTimerActive_ = false;
    }
    deferredRender_ = false;
    if (dragFlushTimerActive_) {
        KillTimer(hwnd_, kDragFlushTimerId);
        dragFlushTimerActive_ = false;
    }
    hasPendingDragPos_ = false;
    if (GetCapture() == hwnd_) {
        ReleaseCapture();
    }

    ShowWindow(hwnd_, SW_HIDE);
    if (onClosed_) {
        onClosed_();
    }
}

void DCompHudWindow::RequestRender() {
    if (!visible_ || !hwnd_ || renderQueued_) return;

    const auto now = std::chrono::steady_clock::now();
    if (lastRenderTime_.time_since_epoch().count() != 0) {
        const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - lastRenderTime_).count();
        if (elapsedMs < static_cast<long long>(kMinFrameIntervalMs)) {
            deferredRender_ = true;
            if (!deferredRenderTimerActive_) {
                const UINT waitMs = static_cast<UINT>(
                    std::max<long long>(1, static_cast<long long>(kMinFrameIntervalMs) - elapsedMs));
                SetTimer(hwnd_, kDeferredRenderTimerId, waitMs, nullptr);
                deferredRenderTimerActive_ = true;
            }
            return;
        }
    }

    renderQueued_ = true;
    PostMessageW(hwnd_, kMsgRender, 0, 0);
}

void DCompHudWindow::SetAnchor(AnchorMode mode, int primaryOffsetDip, int secondaryOffsetDip) {
    anchorMode_ = mode;
    if (mode == AnchorMode::BottomCenter) {
        bottomOffsetDip_ = primaryOffsetDip;
    } else if (mode == AnchorMode::TopCenter) {
        topInsetDip_ = primaryOffsetDip;
    } else {
        rightOffsetDip_ = primaryOffsetDip;
        topInsetDip_ = secondaryOffsetDip;
    }
    Reanchor(true);
}

void DCompHudWindow::Reanchor(bool force) {
    if (!hwnd_) return;
    if (hasCustomPosition_ && !force) {
        EnsureVisibleOnScreen();
        return;
    }
    if (force) {
        hasCustomPosition_ = false;
    }

    HWND target = (host_ && IsWindow(host_)) ? host_ : GetHWnd();
    RECT stage{};
    if (target && IsWindow(target)) {
        RECT client{};
        GetClientRect(target, &client);
        POINT origin{0, 0};
        ClientToScreen(target, &origin);
        stage = {origin.x, origin.y, origin.x + (client.right - client.left), origin.y + (client.bottom - client.top)};
    } else {
        stage = {0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    }

    const int stageW = stage.right - stage.left;
    const int stageH = stage.bottom - stage.top;
    if (stageW <= 0 || stageH <= 0) return;

    int x = 0;
    int y = 0;
    if (anchorMode_ == AnchorMode::BottomCenter) {
        const int offsetDip = bottomOffsetProvider_ ? bottomOffsetProvider_() : bottomOffsetDip_;
        const int bottomOffsetPx = MulDiv(offsetDip, static_cast<int>(dpi_), 96);
        x = stage.left + (stageW - widthPx_) / 2;
        y = std::max(stage.top, stage.top + stageH - heightPx_ - bottomOffsetPx);
    } else if (anchorMode_ == AnchorMode::TopCenter) {
        const int topInsetPx = MulDiv(topInsetDip_, static_cast<int>(dpi_), 96);
        x = stage.left + (stageW - widthPx_) / 2;
        y = std::max(stage.top, stage.top + topInsetPx);
    } else if (anchorMode_ == AnchorMode::Center) {
        x = std::max(stage.left, stage.left + (stageW - widthPx_) / 2);
        y = std::max(stage.top, stage.top + (stageH - heightPx_) / 2);
    } else {
        const int rightOffsetPx = MulDiv(rightOffsetDip_, static_cast<int>(dpi_), 96);
        const int topInsetPx = MulDiv(topInsetDip_, static_cast<int>(dpi_), 96);
        x = std::max(stage.left, stage.left + stageW - widthPx_ - rightOffsetPx);
        y = std::max(stage.top + topInsetPx, stage.top + (stageH - heightPx_) / 2);
    }

    const RectPx content = ContentBoundsPx();
    const int contentW = content.right - content.left;
    const int contentH = content.bottom - content.top;
    RECT contentRect{x + content.left, y + content.top, x + content.right, y + content.bottom};
    if (HMONITOR nearest = MonitorFromRect(&contentRect, MONITOR_DEFAULTTONEAREST)) {
        const RECT bounds = ResolveMonitorClampRect(nearest);
        const int maxContentX = std::max(static_cast<int>(bounds.left), static_cast<int>(bounds.right) - contentW);
        const int maxContentY = std::max(static_cast<int>(bounds.top), static_cast<int>(bounds.bottom) - contentH);
        const int clampedContentX = std::clamp(static_cast<int>(contentRect.left), static_cast<int>(bounds.left), maxContentX);
        const int clampedContentY = std::clamp(static_cast<int>(contentRect.top), static_cast<int>(bounds.top), maxContentY);
        x = clampedContentX - content.left;
        y = clampedContentY - content.top;
    }

    SetWindowPos(hwnd_, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void DCompHudWindow::StartDrag() {
    if (!hwnd_ || !visible_) return;
    if ((GetAsyncKeyState(VK_LBUTTON) & 0x8000) == 0) return;

    RECT rc{};
    if (!GetWindowRect(hwnd_, &rc) || !GetCursorPos(&dragStartCursorPx_)) return;

    dragStartWindowPx_ = {rc.left, rc.top};
    pendingDragPos_ = dragStartWindowPx_;
    hasPendingDragPos_ = false;
    lastDragMoveTime_ = {};
    isDragging_ = true;
    SetCapture(hwnd_);
}

void DCompHudWindow::FlushDragPosition() {
    if (!hwnd_ || !hasPendingDragPos_) return;
    hasPendingDragPos_ = false;
    if (dragFlushTimerActive_) {
        KillTimer(hwnd_, kDragFlushTimerId);
        dragFlushTimerActive_ = false;
    }
    SetWindowPos(
        hwnd_, nullptr,
        pendingDragPos_.x,
        pendingDragPos_.y,
        0, 0,
        SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    lastDragMoveTime_ = std::chrono::steady_clock::now();
}

void DCompHudWindow::EndDrag() {
    if (!isDragging_) return;
    FlushDragPosition();
    isDragging_ = false;
    if (dragFlushTimerActive_ && hwnd_) {
        KillTimer(hwnd_, kDragFlushTimerId);
        dragFlushTimerActive_ = false;
    }
    if (GetCapture() == hwnd_) {
        ReleaseCapture();
    }
    EnsureVisibleOnScreen();
    UpdateClickThroughAtCursor();
}

void DCompHudWindow::SetTemporaryActivatable(bool enable) {
    if (!hwnd_) return;
    if (enable) {
        selfDeactivating_ = false;
        tempActivatable_ = true;
        LONG_PTR exStyle = GetWindowLongPtrW(hwnd_, GWL_EXSTYLE);
        if (exStyle & WS_EX_NOACTIVATE) {
            SetWindowLongPtrW(hwnd_, GWL_EXSTYLE, exStyle & ~WS_EX_NOACTIVATE);
        }
        SetForegroundWindow(hwnd_);
        SetFocus(hwnd_);
        return;
    }

    if (!tempActivatable_) return;
    tempActivatable_ = false;
    LONG_PTR exStyle = GetWindowLongPtrW(hwnd_, GWL_EXSTYLE);
    if ((exStyle & WS_EX_NOACTIVATE) == 0) {
        SetWindowLongPtrW(hwnd_, GWL_EXSTYLE, exStyle | WS_EX_NOACTIVATE);
    }
    const HWND fg = GetForegroundWindow();
    HWND gameHwnd = (host_ && IsWindow(host_)) ? host_ : GetHWnd();
    if ((fg == hwnd_ || (fg && IsChild(hwnd_, fg))) && gameHwnd && IsWindow(gameHwnd)) {
        // Ignore the ensuing WM_ACTIVATE(WA_INACTIVE) so an in-progress click that blurred
        // an inline editor does not cancel pressedId_ before WM_LBUTTONUP arrives.
        selfDeactivating_ = true;
        if (!SetForegroundWindow(gameHwnd)) {
            selfDeactivating_ = false;
        }
    }
}

void DCompHudWindow::RebuildHitRectsPx() {
    hitRectsPx_.clear();
    for (const auto& r : hitRectsDip_) {
        const int left = DipToPx(r.left, dpi_);
        const int top = DipToPx(r.top, dpi_);
        const int right = DipToPx(r.right, dpi_);
        const int bottom = DipToPx(r.bottom, dpi_);
        if (right > left && bottom > top) {
            hitRectsPx_.push_back({left, top, right, bottom});
        }
    }
}

DCompHudWindow::RectPx DCompHudWindow::ContentBoundsPx() const {
    if (hitRectsPx_.empty()) {
        return {0, 0, widthPx_, heightPx_};
    }
    RectPx bounds = hitRectsPx_.front();
    for (size_t i = 1; i < hitRectsPx_.size(); ++i) {
        bounds.left = std::min(bounds.left, hitRectsPx_[i].left);
        bounds.top = std::min(bounds.top, hitRectsPx_[i].top);
        bounds.right = std::max(bounds.right, hitRectsPx_[i].right);
        bounds.bottom = std::max(bounds.bottom, hitRectsPx_[i].bottom);
    }
    return bounds;
}

RECT DCompHudWindow::ResolveMonitorClampRect(HMONITOR mon) const {
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!mon || !GetMonitorInfoW(mon, &mi)) {
        return {0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    }

    // Use full monitor bounds only when the host covers the entire monitor (borderless fullscreen hides the taskbar);
    // otherwise clamp to rcWork so windowed overlays stay clear of the taskbar.
    HWND target = (host_ && IsWindow(host_)) ? host_ : GetHWnd();
    if (target && IsWindow(target)) {
        RECT client{};
        POINT origin{0, 0};
        if (GetClientRect(target, &client) && ClientToScreen(target, &origin)) {
            const RECT hostRect{
                origin.x, origin.y,
                origin.x + (client.right - client.left),
                origin.y + (client.bottom - client.top)};
            if (hostRect.left <= mi.rcMonitor.left && hostRect.top <= mi.rcMonitor.top &&
                hostRect.right >= mi.rcMonitor.right && hostRect.bottom >= mi.rcMonitor.bottom) {
                return mi.rcMonitor;
            }
        }
    }
    return mi.rcWork;
}

bool DCompHudWindow::ApplyDpi(UINT nextDpi, bool reanchor) {
    if (nextDpi == 0 || nextDpi == dpi_) return false;
    dpi_ = nextDpi;
    widthPx_ = std::max(1, MulDiv(widthDip_, static_cast<int>(dpi_), 96));
    heightPx_ = std::max(1, MulDiv(heightDip_, static_cast<int>(dpi_), 96));
    if (hwnd_) {
        SetWindowPos(hwnd_, nullptr, 0, 0, widthPx_, heightPx_, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    EnsureSurface();
    RebuildHitRectsPx();
    if (reanchor) {
        if (!hasCustomPosition_) {
            Reanchor(true);
        } else {
            EnsureVisibleOnScreen();
        }
    }
    UpdateClickThroughAtCursor();
    return true;
}

bool DCompHudWindow::SyncDpi(bool reanchor) {
    if (!hwnd_) return false;
    return ApplyDpi(GetDpiForWindow(hwnd_), reanchor);
}

void DCompHudWindow::EnsureVisibleOnScreen() {
    if (!hwnd_) return;

    RECT winRect{};
    if (!GetWindowRect(hwnd_, &winRect)) return;

    // Evaluate visibility against actual interactive/visible bounds rather than the full transparent canvas
    // (e.g. LiveBar reserves ~330 DIP of transparent flyout headroom above the visible bottom bar).
    const RectPx content = ContentBoundsPx();
    const int contentW = content.right - content.left;
    const int contentH = content.bottom - content.top;
    RECT contentRect{
        winRect.left + content.left,
        winRect.top + content.top,
        winRect.left + content.right,
        winRect.top + content.bottom};

    HMONITOR mon = MonitorFromRect(&contentRect, MONITOR_DEFAULTTONEAREST);
    if (!mon) {
        hasCustomPosition_ = false;
        Reanchor(true);
        return;
    }

    const RECT bounds = ResolveMonitorClampRect(mon);
    RECT overlap{};
    const bool hasOverlap = IntersectRect(&overlap, &contentRect, &bounds) != FALSE;
    const int overlapW = hasOverlap ? (overlap.right - overlap.left) : 0;
    const int overlapH = hasOverlap ? (overlap.bottom - overlap.top) : 0;
    const int minVisibleW = std::min(contentW, DipToPx(100.0f, dpi_));
    const int minVisibleH = std::min(contentH, DipToPx(64.0f, dpi_));
    const int maxTopOverhang = DipToPx(18.0f, dpi_);
    const bool topReachable =
        (contentRect.top >= bounds.top - maxTopOverhang) && (contentRect.top <= bounds.bottom - minVisibleH);

    if (overlapW >= minVisibleW && overlapH >= minVisibleH && topReachable) {
        return;
    }

    const int maxContentX = std::max(static_cast<int>(bounds.left), static_cast<int>(bounds.right) - contentW);
    const int maxContentY = std::max(static_cast<int>(bounds.top), static_cast<int>(bounds.bottom) - contentH);
    const int clampedContentX =
        std::clamp(static_cast<int>(contentRect.left), static_cast<int>(bounds.left), maxContentX);
    const int clampedContentY =
        std::clamp(static_cast<int>(contentRect.top), static_cast<int>(bounds.top), maxContentY);
    const int x = clampedContentX - content.left;
    const int y = clampedContentY - content.top;
    if (x != winRect.left || y != winRect.top) {
        SetWindowPos(hwnd_, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

void DCompHudWindow::SetAlwaysClickThrough(bool enable) {
    alwaysClickThrough_ = enable;
    UpdateClickThroughAtCursor();
}

void DCompHudWindow::SetHitRectsDip(const std::vector<D2D1_RECT_F>& hitRectsDip) {
    if (!hwnd_) return;

    hitRectsDip_ = hitRectsDip;
    RebuildHitRectsPx();
    UpdateClickThroughAtCursor();
}

void DCompHudWindow::SyncZOrder() {
    if (!hwnd_ || !visible_) return;
    const bool fg = IsAppForeground() && (!host_ || !IsWindow(host_) || !IsIconic(host_));
    if (fg) {
        SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        UpdateClickThroughAtCursor();
    } else {
        SetWindowPos(hwnd_, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        HWND fgHwnd = GetForegroundWindow();
        if (fgHwnd && IsWindow(fgHwnd) && fgHwnd != hwnd_) {
            SetWindowPos(hwnd_, fgHwnd, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
        if (onDeactivated_) {
            onDeactivated_();
        }
    }
}

bool DCompHudWindow::IsAppForeground() const {
    HWND fg = GetForegroundWindow();
    if (!fg) return false;
    DWORD fgPid = 0;
    GetWindowThreadProcessId(fg, &fgPid);
    return fgPid == GetCurrentProcessId();
}

void DCompHudWindow::SetClickThrough(bool enable) {
    if (!hwnd_) return;
    if (clickThrough_ != enable) {
        clickThrough_ = enable;

        LONG_PTR exStyle = GetWindowLongPtrW(hwnd_, GWL_EXSTYLE);
        if (enable) {
            exStyle |= WS_EX_TRANSPARENT;
        } else {
            exStyle &= ~WS_EX_TRANSPARENT;
        }
        SetWindowLongPtrW(hwnd_, GWL_EXSTYLE, exStyle);
        SetWindowPos(
            hwnd_, nullptr, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED | SWP_NOREDRAW);
    }

    if (enable && visible_) {
        if (!hitPollActive_) {
            SetTimer(hwnd_, kHitPollTimerId, kHitPollIntervalMs, nullptr);
            hitPollActive_ = true;
            lastPollCursor_ = {LONG_MIN, LONG_MIN};
        }
    } else if (hitPollActive_) {
        KillTimer(hwnd_, kHitPollTimerId);
        hitPollActive_ = false;
    }
}

bool DCompHudWindow::IsPointInHitRects(POINT clientPt) const {
    if (hitRectsPx_.empty()) {
        return clientPt.x >= 0 && clientPt.y >= 0 && clientPt.x < widthPx_ && clientPt.y < heightPx_;
    }
    return std::ranges::any_of(hitRectsPx_, [&](const auto& r) {
        return clientPt.x >= r.left && clientPt.x < r.right &&
               clientPt.y >= r.top && clientPt.y < r.bottom;
    });
}

void DCompHudWindow::UpdateClickThroughAtCursor() {
    if (!hwnd_ || !visible_ || isDragging_ || GetCapture() == hwnd_) return;
    if (alwaysClickThrough_) {
        SetClickThrough(true);
        if (hitPollActive_) {
            KillTimer(hwnd_, kHitPollTimerId);
            hitPollActive_ = false;
        }
        return;
    }
    if (hitRectsPx_.empty()) {
        SetClickThrough(false);
        return;
    }

    POINT pt{};
    if (!GetCursorPos(&pt)) return;
    ScreenToClient(hwnd_, &pt);

    const bool inside = IsAppForeground() && IsPointInHitRects(pt);
    SetClickThrough(!inside);
}

void DCompHudWindow::Render() {
    renderQueued_ = false;
    deferredRender_ = false;
    if (deferredRenderTimerActive_ && hwnd_) {
        KillTimer(hwnd_, kDeferredRenderTimerId);
        deferredRenderTimerActive_ = false;
    }
    if (!hwnd_ || !visible_ || !d2dCtx_ || !d3dCtx_ || !EnsureSurface()) return;
    lastRenderTime_ = std::chrono::steady_clock::now();

    bool animating = false;
    d2dCtx_->SetTarget(targetBmp_.Get());
    d2dCtx_->SetDpi(static_cast<float>(dpi_), static_cast<float>(dpi_));
    d2dCtx_->BeginDraw();
    d2dCtx_->Clear(D2D1::ColorF(0, 0, 0, 0));

    if (renderFn_) {
        const D2D1_SIZE_F sizeDip{
            static_cast<float>(widthDip_),
            static_cast<float>(heightDip_)};
        animating = renderFn_(d2dCtx_.Get(), sizeDip);
    }

    const HRESULT endHr = d2dCtx_->EndDraw();
    if (SUCCEEDED(endHr)) {
        d3dCtx_->CopyResource(stageTex_.Get(), rtTex_.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (SUCCEEDED(d3dCtx_->Map(stageTex_.Get(), 0, D3D11_MAP_READ, 0, &mapped))) {
            const UINT rowBytes = static_cast<UINT>(surfaceW_) * 4;
            const uint8_t* src = static_cast<const uint8_t*>(mapped.pData);
            uint8_t* dst = static_cast<uint8_t*>(dibBits_);
            if (mapped.RowPitch == rowBytes) {
                std::memcpy(dst, src, static_cast<size_t>(rowBytes) * surfaceH_);
            } else {
                for (int y = 0; y < surfaceH_; ++y) {
                    std::memcpy(dst, src, rowBytes);
                    src += mapped.RowPitch;
                    dst += rowBytes;
                }
            }
            d3dCtx_->Unmap(stageTex_.Get(), 0);

            SIZE sz{surfaceW_, surfaceH_};
            POINT ptSrc{0, 0};
            BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
            UpdateLayeredWindow(hwnd_, nullptr, nullptr, &sz, memDc_, &ptSrc, 0, &bf, ULW_ALPHA);
        }
    }

    UpdateAnimTimer(animating);
}

void DCompHudWindow::UpdateAnimTimer(bool animating) {
    if (!hwnd_) return;
    if (animWaitTimer_) {
        if (animating && !animTimerActive_) {
            animTimerActive_ = true;
            LARGE_INTEGER dueTime{};
            dueTime.QuadPart = -static_cast<LONGLONG>(kAnimIntervalMs) * 10000LL;
            SetWaitableTimer(animWaitTimer_, &dueTime, static_cast<LONG>(kAnimIntervalMs), nullptr, nullptr, FALSE);
        } else if (!animating && animTimerActive_) {
            animTimerActive_ = false;
            CancelWaitableTimer(animWaitTimer_);
        }
        return;
    }

    if (animating && !animTimerActive_) {
        animTimerActive_ = true;
        SetTimer(hwnd_, kAnimTimerId, kAnimIntervalMs, nullptr);
    } else if (!animating && animTimerActive_) {
        animTimerActive_ = false;
        KillTimer(hwnd_, kAnimTimerId);
    }
}

D2D1_POINT_2F DCompHudWindow::ClientPxToDip(LPARAM lParam) const {
    const float scale = DpiScale();
    return D2D1::Point2F(
        static_cast<float>(GET_X_LPARAM(lParam)) / scale,
        static_cast<float>(GET_Y_LPARAM(lParam)) / scale);
}

LRESULT CALLBACK DCompHudWindow::StaticWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    DCompHudWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<DCompHudWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<DCompHudWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (!self) return DefWindowProcW(hwnd, msg, wParam, lParam);
    return self->WndProc(hwnd, msg, wParam, lParam);
}

LRESULT DCompHudWindow::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_MOUSEACTIVATE:
        return (tempActivatable_ || !noActivate_) ? MA_ACTIVATE : MA_NOACTIVATE;

    case WM_ACTIVATE:
        if (LOWORD(wParam) == WA_INACTIVE) {
            if (selfDeactivating_) {
                selfDeactivating_ = false;
                return 0;
            }
            if (tempActivatable_) {
                tempActivatable_ = false;
                LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
                if ((exStyle & WS_EX_NOACTIVATE) == 0) {
                    SetWindowLongPtrW(hwnd, GWL_EXSTYLE, exStyle | WS_EX_NOACTIVATE);
                }
            }
            if (onDeactivated_) {
                onDeactivated_();
            }
        } else {
            selfDeactivating_ = false;
        }
        return 0;

    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT:
        ValidateRect(hwnd, nullptr);
        return 0;

    case WM_DPICHANGED: {
        if (ApplyDpi(HIWORD(wParam), true)) {
            RequestRender();
        }
        return 0;
    }

    case WM_NCHITTEST: {
        if (alwaysClickThrough_) {
            return HTTRANSPARENT;
        }
        if (!hitRectsPx_.empty()) {
            POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ScreenToClient(hwnd, &pt);
            if (!IsPointInHitRects(pt)) {
                return HTNOWHERE;
            }
        }
        return HTCLIENT;
    }

    case kMsgRender:
        Render();
        return 0;

    case WM_TIMER:
        if (wParam == kAnimTimerId) {
            Render();
            return 0;
        }
        if (wParam == kDeferredRenderTimerId) {
            KillTimer(hwnd, kDeferredRenderTimerId);
            deferredRenderTimerActive_ = false;
            if (deferredRender_) {
                Render();
            }
            return 0;
        }
        if (wParam == kDragFlushTimerId) {
            KillTimer(hwnd, kDragFlushTimerId);
            dragFlushTimerActive_ = false;
            if (isDragging_) {
                FlushDragPosition();
            }
            return 0;
        }
        if (wParam == kHitPollTimerId) {
            if (!visible_ || !clickThrough_ || hitRectsPx_.empty()) {
                KillTimer(hwnd, kHitPollTimerId);
                hitPollActive_ = false;
                return 0;
            }
            POINT screenPt{};
            if (GetCursorPos(&screenPt)) {
                lastPollCursor_ = screenPt;
                POINT clientPt = screenPt;
                ScreenToClient(hwnd, &clientPt);
                if (IsAppForeground() && IsPointInHitRects(clientPt)) {
                    SetClickThrough(false);
                }
            }
            return 0;
        }
        break;

    case WM_CAPTURECHANGED:
        if (reinterpret_cast<HWND>(lParam) != hwnd) {
            const bool wasDragging = isDragging_;
            isDragging_ = false;
            hasPendingDragPos_ = false;
            if (dragFlushTimerActive_) {
                KillTimer(hwnd, kDragFlushTimerId);
                dragFlushTimerActive_ = false;
            }
            if (wasDragging) {
                EnsureVisibleOnScreen();
            }
            if (inputFn_) {
                inputFn_(hwnd, msg, wParam, lParam, {0.0f, 0.0f});
            }
            UpdateClickThroughAtCursor();
        }
        return 0;

    case WM_MOUSEMOVE: {
        if (isDragging_) {
            if ((wParam & MK_LBUTTON) == 0 || (GetAsyncKeyState(VK_LBUTTON) & 0x8000) == 0) {
                EndDrag();
                return 0;
            }
            POINT cursorScreen{};
            if (GetCursorPos(&cursorScreen)) {
                const int dx = cursorScreen.x - dragStartCursorPx_.x;
                const int dy = cursorScreen.y - dragStartCursorPx_.y;
                const POINT targetPos{dragStartWindowPx_.x + dx, dragStartWindowPx_.y + dy};
                if (dx != 0 || dy != 0) {
                    hasCustomPosition_ = true;
                }
                if (targetPos.x != pendingDragPos_.x || targetPos.y != pendingDragPos_.y) {
                    pendingDragPos_ = targetPos;
                    const auto now = std::chrono::steady_clock::now();
                    const auto elapsedMs = (lastDragMoveTime_.time_since_epoch().count() == 0)
                        ? static_cast<long long>(kMinFrameIntervalMs)
                        : std::chrono::duration_cast<std::chrono::milliseconds>(now - lastDragMoveTime_).count();
                    if (elapsedMs >= static_cast<long long>(kMinFrameIntervalMs)) {
                        hasPendingDragPos_ = true;
                        FlushDragPosition();
                    } else {
                        hasPendingDragPos_ = true;
                        if (!dragFlushTimerActive_) {
                            const UINT waitMs = static_cast<UINT>(
                                std::max<long long>(1, static_cast<long long>(kMinFrameIntervalMs) - elapsedMs));
                            SetTimer(hwnd, kDragFlushTimerId, waitMs, nullptr);
                            dragFlushTimerActive_ = true;
                        }
                    }
                }
            }
            return 0;
        }

        const POINT ptPx{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        if (GetCapture() != hwnd && !hitRectsPx_.empty() && !IsPointInHitRects(ptPx)) {
            if (trackingMouse_) {
                trackingMouse_ = false;
                if (inputFn_) {
                    inputFn_(hwnd, WM_MOUSELEAVE, 0, 0, {-1.0f, -1.0f});
                }
            }
            SetClickThrough(true);
            return 0;
        }

        if (!trackingMouse_) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            if (TrackMouseEvent(&tme)) {
                trackingMouse_ = true;
            }
        }
        if (inputFn_) {
            inputFn_(hwnd, msg, wParam, lParam, ClientPxToDip(lParam));
        }
        if (cursorFn_ && GetCapture() == hwnd) {
            if (HCURSOR cur = cursorFn_(ClientPxToDip(lParam))) {
                SetCursor(cur);
            }
        }
        return 0;
    }

    case WM_MOUSELEAVE:
        trackingMouse_ = false;
        if (inputFn_) {
            inputFn_(hwnd, msg, wParam, lParam, {-1.0f, -1.0f});
        }
        UpdateClickThroughAtCursor();
        return 0;

    case WM_LBUTTONDOWN:
        if (!isDragging_) {
            SetCapture(hwnd);
        }
        if (inputFn_) {
            inputFn_(hwnd, msg, wParam, lParam, ClientPxToDip(lParam));
        }
        if (cursorFn_ && GetCapture() == hwnd) {
            if (HCURSOR cur = cursorFn_(ClientPxToDip(lParam))) {
                SetCursor(cur);
            }
        }
        return 0;

    case WM_LBUTTONUP:
        if (isDragging_) {
            EndDrag();
            return 0;
        }
        if (inputFn_) {
            inputFn_(hwnd, msg, wParam, lParam, ClientPxToDip(lParam));
        }
        if (GetCapture() == hwnd) {
            ReleaseCapture();
            UpdateClickThroughAtCursor();
        }
        return 0;

    case WM_RBUTTONDOWN:
        if (isDragging_) {
            EndDrag();
            return 0;
        }
        if (inputFn_ && inputFn_(hwnd, msg, wParam, lParam, ClientPxToDip(lParam))) {
            return 0;
        }
        break;

    case WM_MOUSEWHEEL: {
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        ScreenToClient(hwnd, &pt);
        const float scale = DpiScale();
        const D2D1_POINT_2F ptDip{static_cast<float>(pt.x) / scale, static_cast<float>(pt.y) / scale};
        if (inputFn_ && inputFn_(hwnd, msg, wParam, lParam, ptDip)) {
            return 0;
        }
        break;
    }

    case WM_KEYDOWN:
    case WM_CHAR:
        if (inputFn_ && inputFn_(hwnd, msg, wParam, lParam, {0.0f, 0.0f})) {
            return 0;
        }
        if (msg == WM_KEYDOWN) {
            HWND gameHwnd = (host_ && IsWindow(host_)) ? host_ : GetHWnd();
            if (gameHwnd && IsWindow(gameHwnd)) {
                PostMessageW(gameHwnd, WM_KEYDOWN, wParam, lParam);
            }
        }
        return 0;

    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT && cursorFn_) {
            POINT pt{};
            if (GetCursorPos(&pt)) {
                ScreenToClient(hwnd, &pt);
                const float scale = DpiScale();
                const D2D1_POINT_2F ptDip{static_cast<float>(pt.x) / scale, static_cast<float>(pt.y) / scale};
                if (HCURSOR cur = cursorFn_(ptDip)) {
                    SetCursor(cur);
                    return TRUE;
                }
            }
        }
        break;

    case WM_CLOSE:
        Hide();
        return 0;

    case WM_IME_SETCONTEXT:
        lParam &= ~ISC_SHOWUIALL;
        return DefWindowProcW(hwnd, msg, wParam, lParam);

    case WM_IME_STARTCOMPOSITION:
    case WM_IME_COMPOSITION:
    case WM_IME_NOTIFY:
        return 0;

    default:
        break;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace D2dUI
