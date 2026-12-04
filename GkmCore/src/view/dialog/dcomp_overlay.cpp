/**
 * @file dcomp_overlay.cpp
 * @brief Unowned DirectComposition overlay window anchored to a host HWND across threads.
 *
 * Key Mechanisms:
 * - Unowned Overlay Isolation: Creates a WS_EX_NOACTIVATE popup with hwndParent = nullptr so
 *   dedicated-thread input, timers, and Z-order never attach to or stall on the game thread.
 * - Continuous Host Sync: Polls host client geometry, monitor DPI, and foreground Z-order on a
 *   16ms timer while visible so dragging or moving across monitors keeps hit-testing aligned.
 */

#include "dcomp_overlay.hpp"

#include <imm.h>
#include <windows.h>

#include <algorithm>

#pragma comment(lib, "dwrite.lib")

namespace {

constexpr UINT_PTR kAnimTimerId = 1;
constexpr UINT_PTR kSyncTimerId = 2;
constexpr UINT kAnimIntervalMs = 16;
constexpr UINT kSyncIntervalMs = 16;
constexpr UINT kMsgRender = WM_APP + 50;

} // namespace

DCompOverlay::~DCompOverlay() {
    Destroy();
}

bool DCompOverlay::Create(HWND owner, const wchar_t* className, const wchar_t* title) {
    if (hwnd_) return true;
    host_ = owner;

    HINSTANCE modInst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = modInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = className;
    RegisterClassExW(&wc);

    RECT rc{0, 0, 1, 1};
    POINT pt{0, 0};
    if (owner && IsWindow(owner)) {
        if (!GetClientRect(owner, &rc)) {
            rc = {0, 0, 1, 1};
        }
        ClientToScreen(owner, &pt);
    }
    const int initW = std::max(1, static_cast<int>(rc.right - rc.left));
    const int initH = std::max(1, static_cast<int>(rc.bottom - rc.top));

    // Keep hwndParent null so Win32 never attaches this UI thread's input queue to the game thread.
    hwnd_ = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP | WS_EX_NOACTIVATE,
        className,
        title,
        WS_POPUP,
        pt.x,
        pt.y,
        initW,
        initH,
        nullptr,
        nullptr,
        modInst,
        this);
    if (!hwnd_) return false;
    ImmAssociateContext(hwnd_, nullptr);

    const UINT hostDpi = (host_ && IsWindow(host_)) ? GetDpiForWindow(host_) : 0;
    const UINT winDpi = GetDpiForWindow(hwnd_);
    const UINT dpi = winDpi > 0 ? winDpi : hostDpi;
    dpiScale_ = (dpi > 0) ? (static_cast<float>(dpi) / 96.0f) : 1.0f;

    if (!InitPipeline(initW, initH)) {
        Destroy();
        return false;
    }

    UpdateAnchor(false);
    if (!d2dCtx_ || !swapChain_ || !dcomp_) {
        Destroy();
        return false;
    }
    return true;
}

void DCompOverlay::StopTimers() {
    if (!hwnd_) {
        animTimer_ = false;
        syncTimer_ = false;
        return;
    }
    if (animTimer_) {
        KillTimer(hwnd_, kAnimTimerId);
        animTimer_ = false;
    }
    if (syncTimer_) {
        KillTimer(hwnd_, kSyncTimerId);
        syncTimer_ = false;
    }
}

void DCompOverlay::Destroy() {
    StopTimers();
    visible_ = false;
    renderQueued_ = false;
    hasAnchor_ = false;

    if (hwnd_) {
        if (GetCapture() == hwnd_) {
            ReleaseCapture();
        }
        HWND hwnd = hwnd_;
        hwnd_ = nullptr;
        DestroyWindow(hwnd);
    }

    ReleasePipeline();
}

// ==================== Render Pipeline ====================

bool DCompOverlay::InitPipelineWithDriver(D3D_DRIVER_TYPE driverType, int w, int h) {
    HRESULT hr = D3D11CreateDevice(
        nullptr,
        driverType,
        nullptr,
        D3D11_CREATE_DEVICE_BGRA_SUPPORT,
        nullptr,
        0,
        D3D11_SDK_VERSION,
        &d3d_,
        nullptr,
        nullptr);
    if (FAILED(hr)) return false;
    if (FAILED(d3d_.As(&dxgi_))) return false;
    if (FAILED(dxgi_->GetAdapter(&adapter_))) return false;
    if (FAILED(adapter_->GetParent(IID_PPV_ARGS(&dxgiFactory_)))) return false;

    DXGI_SWAP_CHAIN_DESC1 scd{};
    scd.Width = static_cast<UINT>(w);
    scd.Height = static_cast<UINT>(h);
    scd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    scd.SampleDesc.Count = 1;
    scd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scd.BufferCount = 2;
    scd.Scaling = DXGI_SCALING_STRETCH;
    scd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    scd.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
    if (FAILED(dxgiFactory_->CreateSwapChainForComposition(d3d_.Get(), &scd, nullptr, &swapChain_))) {
        return false;
    }

    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, IID_PPV_ARGS(&d2dFactory_)))) return false;
    if (FAILED(d2dFactory_->CreateDevice(dxgi_.Get(), &d2dDevice_))) return false;
    if (FAILED(d2dDevice_->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &d2dCtx_))) return false;

    if (FAILED(DWriteCreateFactory(
            DWRITE_FACTORY_TYPE_SHARED,
            __uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown**>(dwrite_.GetAddressOf())))) {
        return false;
    }

    // DC works at 96 DPI in physical pixels; grayscale AA avoids subpixel hints at the wrong DPI.
    d2dCtx_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

    if (FAILED(DCompositionCreateDevice(dxgi_.Get(), IID_PPV_ARGS(&dcomp_)))) return false;
    if (FAILED(dcomp_->CreateTargetForHwnd(hwnd_, TRUE, &compTarget_))) return false;
    if (FAILED(dcomp_->CreateVisual(&visual_))) return false;
    if (FAILED(compTarget_->SetRoot(visual_.Get()))) return false;
    if (FAILED(visual_->SetContent(swapChain_.Get()))) return false;
    dcomp_->Commit();
    return true;
}

bool DCompOverlay::InitPipeline(int w, int h) {
    width_ = std::max(1, w);
    height_ = std::max(1, h);

    if (InitPipelineWithDriver(D3D_DRIVER_TYPE_HARDWARE, width_, height_)) {
        return true;
    }
    ReleasePipeline();
    if (InitPipelineWithDriver(D3D_DRIVER_TYPE_WARP, width_, height_)) {
        return true;
    }
    ReleasePipeline();
    return false;
}

void DCompOverlay::ReleasePipeline() {
    if (d2dCtx_) {
        d2dCtx_->SetTarget(nullptr);
    }
    visual_.Reset();
    compTarget_.Reset();
    dcomp_.Reset();
    swapChain_.Reset();
    d2dCtx_.Reset();
    d2dDevice_.Reset();
    d2dFactory_.Reset();
    dxgiFactory_.Reset();
    adapter_.Reset();
    dxgi_.Reset();
    d3d_.Reset();
    dwrite_.Reset();
}

// ==================== Show / Anchor / Z-Order ====================

bool DCompOverlay::IsAppForeground() const {
    HWND fg = GetForegroundWindow();
    if (!fg) return false;
    DWORD fgPid = 0;
    GetWindowThreadProcessId(fg, &fgPid);
    return fgPid == GetCurrentProcessId();
}

bool DCompOverlay::IsWindowAboveHost() const {
    if (!hwnd_ || !host_ || !IsWindow(host_)) return true;
    for (HWND cur = GetWindow(host_, GW_HWNDPREV); cur; cur = GetWindow(cur, GW_HWNDPREV)) {
        if (cur == hwnd_) return true;
    }
    return false;
}

void DCompOverlay::SyncZOrder(bool showWindow) {
    if (!hwnd_ || !visible_) return;

    const bool hostValid = host_ && IsWindow(host_);
    const bool hostHidden = hostValid && (IsIconic(host_) || !IsWindowVisible(host_));
    if (hostHidden) {
        if (IsWindowVisible(hwnd_)) {
            if (GetCapture() == hwnd_) {
                ReleaseCapture();
            }
            ShowWindow(hwnd_, SW_HIDE);
        }
        return;
    }

    const bool fg = IsAppForeground();
    const bool isTopmost = (GetWindowLongPtrW(hwnd_, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
    const bool hostTopmost = hostValid && ((GetWindowLongPtrW(host_, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0);
    const UINT showFlags = (showWindow || !IsWindowVisible(hwnd_)) ? SWP_SHOWWINDOW : 0;

    if (fg) {
        if (!isTopmost || showFlags || (hostTopmost && !IsWindowAboveHost())) {
            SetWindowPos(
                hwnd_,
                HWND_TOPMOST,
                0,
                0,
                0,
                0,
                SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | showFlags);
        }
        lastAppForeground_ = true;
        return;
    }

    if (isTopmost || lastAppForeground_ || showFlags) {
        lastAppForeground_ = false;
        if (isTopmost || showFlags) {
            SetWindowPos(
                hwnd_,
                HWND_NOTOPMOST,
                0,
                0,
                0,
                0,
                SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | showFlags);
        }
        HWND fgHwnd = GetForegroundWindow();
        if (fgHwnd && IsWindow(fgHwnd) && fgHwnd != hwnd_) {
            SetWindowPos(hwnd_, fgHwnd, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
        if (deactivatedFn_) {
            deactivatedFn_();
        }
    }
}

void DCompOverlay::Show() {
    if (!hwnd_) return;
    if (GetCapture() == hwnd_) {
        ReleaseCapture();
    }
    visible_ = true;

    if (!syncTimer_) {
        syncTimer_ = true;
        SetTimer(hwnd_, kSyncTimerId, kSyncIntervalMs, nullptr);
    }

    if (host_ && IsWindow(host_) && (IsIconic(host_) || !IsWindowVisible(host_))) {
        if (IsWindowVisible(hwnd_)) {
            ShowWindow(hwnd_, SW_HIDE);
        }
        return;
    }

    UpdateAnchor(false);
    if (!d2dCtx_ || !swapChain_ || !dcomp_) return;
    Render();
    SyncZOrder(true);
}

void DCompOverlay::Hide() {
    if (!visible_ || !hwnd_) return;
    visible_ = false;
    renderQueued_ = false;
    StopTimers();

    if (GetCapture() == hwnd_) {
        ReleaseCapture();
    }
    ShowWindow(hwnd_, SW_HIDE);
}

bool DCompOverlay::UpdateAnchor(bool allowRequestRender) {
    if (updatingAnchor_ || !host_ || !hwnd_ || !IsWindow(host_)) return false;
    updatingAnchor_ = true;
    const float prevDpiScale = dpiScale_;

    RECT rc{};
    POINT pt{0, 0};
    if (!GetClientRect(host_, &rc) || !ClientToScreen(host_, &pt)) {
        updatingAnchor_ = false;
        return false;
    }

    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) {
        updatingAnchor_ = false;
        return false;
    }

    const bool sizeChanged = (w != width_ || h != height_);
    const bool posChanged = (!hasAnchor_ || pt.x != lastAnchorX_ || pt.y != lastAnchorY_);

    if (sizeChanged) {
        width_ = w;
        height_ = h;
        if (swapChain_) {
            const HRESULT hr = swapChain_->ResizeBuffers(
                0, static_cast<UINT>(w), static_cast<UINT>(h), DXGI_FORMAT_UNKNOWN, 0);
            if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
                ReleasePipeline();
                InitPipeline(w, h);
            }
        }
    }

    if (sizeChanged || posChanged) {
        lastAnchorX_ = pt.x;
        lastAnchorY_ = pt.y;
        hasAnchor_ = true;
        SetWindowPos(hwnd_, nullptr, pt.x, pt.y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
    }

    const UINT hostDpi = GetDpiForWindow(host_);
    const UINT winDpi = GetDpiForWindow(hwnd_);
    const UINT dpi = winDpi > 0 ? winDpi : hostDpi;
    const float nextScale = (dpi > 0) ? (static_cast<float>(dpi) / 96.0f) : 1.0f;
    dpiScale_ = nextScale;
    const bool dpiChanged = (dpiScale_ != prevDpiScale);

    updatingAnchor_ = false;

    if (allowRequestRender && (sizeChanged || dpiChanged)) {
        RequestRender();
    }
    return sizeChanged || dpiChanged;
}

void DCompOverlay::SyncWithHost() {
    if (!hwnd_ || !visible_) return;
    if (!host_ || !IsWindow(host_)) {
        Hide();
        return;
    }
    if (IsIconic(host_) || !IsWindowVisible(host_)) {
        SyncZOrder(false);
        return;
    }

    const bool wasHidden = !IsWindowVisible(hwnd_);
    UpdateAnchor(!wasHidden);
    if (wasHidden) {
        Render();
    }
    SyncZOrder(wasHidden);
}

void DCompOverlay::SyncAnchor() {
    SyncWithHost();
}

void DCompOverlay::RequestRender() {
    if (!visible_ || !hwnd_ || renderQueued_) return;
    renderQueued_ = true;
    PostMessageW(hwnd_, kMsgRender, 0, 0);
}

// ==================== Render ====================

void DCompOverlay::Render() {
    renderQueued_ = false;
    if (!visible_ || !hwnd_ || !d2dCtx_ || !swapChain_ || !dcomp_) return;

    UpdateAnchor(false);
    if (!d2dCtx_ || !swapChain_ || !dcomp_) return;

    ComPtr<IDXGISurface> backBuffer;
    HRESULT hr = swapChain_->GetBuffer(0, IID_PPV_ARGS(&backBuffer));
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
        ReleasePipeline();
        if (!InitPipeline(width_, height_) || FAILED(swapChain_->GetBuffer(0, IID_PPV_ARGS(&backBuffer)))) {
            return;
        }
    } else if (FAILED(hr)) {
        return;
    }

    ComPtr<ID2D1Bitmap1> target;
    D2D1_BITMAP_PROPERTIES1 bp{};
    bp.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
    bp.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
    bp.bitmapOptions = D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW;
    if (FAILED(d2dCtx_->CreateBitmapFromDxgiSurface(backBuffer.Get(), &bp, &target))) return;

    d2dCtx_->SetTarget(target.Get());
    d2dCtx_->BeginDraw();
    d2dCtx_->Clear(D2D1::ColorF(0, 0, 0, 0));

    bool animating = false;
    if (renderFn_) {
        const D2D1_SIZE_F sizeDip{
            static_cast<float>(width_) / dpiScale_,
            static_cast<float>(height_) / dpiScale_,
        };
        animating = renderFn_(d2dCtx_.Get(), sizeDip);
    }

    if (FAILED(d2dCtx_->EndDraw())) {
        d2dCtx_->SetTarget(nullptr);
        return;
    }
    d2dCtx_->SetTarget(nullptr);

    hr = swapChain_->Present(0, 0);
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
        ReleasePipeline();
        InitPipeline(width_, height_);
        RequestRender();
        return;
    }
    dcomp_->Commit();

    if (visible_ && animating && !animTimer_) {
        animTimer_ = true;
        SetTimer(hwnd_, kAnimTimerId, kAnimIntervalMs, nullptr);
    } else if ((!visible_ || !animating) && animTimer_) {
        animTimer_ = false;
        KillTimer(hwnd_, kAnimTimerId);
    }
}

// ==================== Window Proc ====================

LRESULT CALLBACK DCompOverlay::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    DCompOverlay* self = nullptr;
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<DCompOverlay*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<DCompOverlay*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (!self) return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;

    case kMsgRender:
        self->Render();
        return 0;

    case WM_TIMER:
        if (wParam == kAnimTimerId) {
            self->Render();
        } else if (wParam == kSyncTimerId) {
            self->SyncWithHost();
        }
        return 0;

    case WM_DPICHANGED: {
        const UINT dpi = HIWORD(wParam);
        const float nextScale = (dpi > 0) ? (static_cast<float>(dpi) / 96.0f) : 1.0f;
        if (nextScale != self->dpiScale_) {
            self->dpiScale_ = nextScale;
        }
        self->UpdateAnchor(false);
        self->RequestRender();
        return 0;
    }

    case WM_CAPTURECHANGED:
        if (reinterpret_cast<HWND>(lParam) != hwnd && self->inputFn_) {
            self->inputFn_(hwnd, msg, wParam, lParam);
        }
        return 0;

    case WM_CANCELMODE:
        if (GetCapture() == hwnd) {
            ReleaseCapture();
        }
        if (self->inputFn_) {
            self->inputFn_(hwnd, WM_CAPTURECHANGED, 0, 0);
        }
        return 0;

    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_MOUSEMOVE:
    case WM_MOUSELEAVE:
    case WM_MOUSEWHEEL:
        if (self->inputFn_) {
            self->inputFn_(hwnd, msg, wParam, lParam);
        }
        return 0;

    case WM_CLOSE:
        if (self->closeFn_) {
            self->closeFn_();
        } else {
            self->Hide();
        }
        return 0;

    case WM_NCDESTROY:
        self->StopTimers();
        self->hwnd_ = nullptr;
        self->visible_ = false;
        self->renderQueued_ = false;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        return DefWindowProcW(hwnd, msg, wParam, lParam);

    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT:
        ValidateRect(hwnd, nullptr);
        return 0;

    case WM_IME_SETCONTEXT:
        lParam &= ~ISC_SHOWUIALL;
        return DefWindowProcW(hwnd, msg, wParam, lParam);

    case WM_IME_STARTCOMPOSITION:
    case WM_IME_COMPOSITION:
    case WM_IME_NOTIFY:
        return 0;

    default:
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}
