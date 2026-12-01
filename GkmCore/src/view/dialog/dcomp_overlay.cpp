#include "dcomp_overlay.hpp"

#include <windows.h>
#include <imm.h>

#pragma comment(lib, "dwrite.lib")

namespace
{
constexpr UINT_PTR kAnimTimerId = 1;
constexpr UINT kAnimIntervalMs = 16;
}

DCompOverlay::~DCompOverlay()
{
    Destroy();
}

bool DCompOverlay::Create(HWND owner, const wchar_t* className, const wchar_t* title)
{
    if (hwnd_)
        return true;
    host_ = owner;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.lpszClassName = className;
    RegisterClassExW(&wc);

    RECT rc;
    GetClientRect(owner, &rc);
    POINT pt{0, 0};
    ClientToScreen(owner, &pt);

    hwnd_ = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP,
        className, title,
        WS_POPUP,
        pt.x, pt.y, rc.right - rc.left, rc.bottom - rc.top,
        owner, nullptr, wc.hInstance, this);
    if (!hwnd_)
        return false;
    ImmAssociateContext(hwnd_, nullptr);

    const UINT dpi = GetDpiForWindow(hwnd_);
    dpiScale_ = (dpi > 0) ? (dpi / 96.0f) : 1.0f;

    if (!InitPipeline(rc.right - rc.left, rc.bottom - rc.top))
    {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
        return false;
    }

    return true;
}

void DCompOverlay::Destroy()
{
    if (animTimer_ && hwnd_)
        KillTimer(hwnd_, kAnimTimerId);
    animTimer_ = false;

    if (hwnd_)
    {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
}

// ==================== Render Pipeline ====================

bool DCompOverlay::InitPipeline(int w, int h)
{
    width_ = w;
    height_ = h;

    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                   D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                                   D3D11_SDK_VERSION, &d3d_, nullptr, nullptr);
    if (FAILED(hr))
        return false;
    if (FAILED(d3d_.As(&dxgi_)))
        return false;
    if (FAILED(dxgi_->GetAdapter(&adapter_)))
        return false;
    if (FAILED(adapter_->GetParent(IID_PPV_ARGS(&dxgiFactory_))))
        return false;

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
    if (FAILED(dxgiFactory_->CreateSwapChainForComposition(d3d_.Get(), &scd, nullptr, &swapChain_)))
        return false;

    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, IID_PPV_ARGS(&d2dFactory_))))
        return false;
    if (FAILED(d2dFactory_->CreateDevice(dxgi_.Get(), &d2dDevice_)))
        return false;
    if (FAILED(d2dDevice_->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &d2dCtx_)))
        return false;

    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(dwrite_.GetAddressOf()))))
        return false;

    // DC works at 96 DPI in physical pixels; grayscale AA avoids subpixel hints at the wrong DPI
    d2dCtx_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

    if (FAILED(DCompositionCreateDevice(dxgi_.Get(), IID_PPV_ARGS(&dcomp_))))
        return false;
    if (FAILED(dcomp_->CreateTargetForHwnd(hwnd_, TRUE, &compTarget_)))
        return false;
    if (FAILED(dcomp_->CreateVisual(&visual_)))
        return false;
    if (FAILED(compTarget_->SetRoot(visual_.Get())))
        return false;
    visual_->SetContent(swapChain_.Get());
    dcomp_->Commit();
    return true;
}

// ==================== Show / Anchor ====================

void DCompOverlay::Show()
{
    if (visible_ || !hwnd_)
        return;
    visible_ = true;
    UpdateAnchor();
    ShowWindow(hwnd_, SW_SHOWNORMAL);
    SetWindowPos(hwnd_, HWND_TOP, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
    SetForegroundWindow(hwnd_);
    SetFocus(hwnd_);
    RequestRender();
}

void DCompOverlay::Hide()
{
    if (!visible_ || !hwnd_)
        return;
    visible_ = false;
    ShowWindow(hwnd_, SW_HIDE);
    if (animTimer_)
    {
        KillTimer(hwnd_, kAnimTimerId);
        animTimer_ = false;
    }
    if (host_ && IsWindow(host_))
    {
        SetForegroundWindow(host_);
        SetFocus(host_);
    }
}

void DCompOverlay::UpdateAnchor()
{
    if (!host_ || !hwnd_ || !IsWindow(host_))
        return;

    RECT rc;
    if (!GetClientRect(host_, &rc))
        return;
    POINT pt{0, 0};
    ClientToScreen(host_, &pt);
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0)
        return;

    if (w != width_ || h != height_)
    {
        width_ = w;
        height_ = h;
        if (swapChain_)
            swapChain_->ResizeBuffers(0, static_cast<UINT>(w), static_cast<UINT>(h),
                                      DXGI_FORMAT_UNKNOWN, 0);
    }

    SetWindowPos(hwnd_, nullptr, pt.x, pt.y, w, h,
                 SWP_NOZORDER | SWP_NOACTIVATE);
}

void DCompOverlay::RequestRender()
{
    if (visible_)
        Render();
}

// ==================== Render ====================

void DCompOverlay::Render()
{
    if (!visible_ || !d2dCtx_ || !swapChain_ || !dcomp_)
        return;

    if (host_ && hwnd_)
    {
        RECT rc;
        GetClientRect(host_, &rc);
        POINT pt{0, 0};
        ClientToScreen(host_, &pt);
        if (rc.right - rc.left != width_ || rc.bottom - rc.top != height_ ||
            pt.x != lastAnchorX_ || pt.y != lastAnchorY_)
        {
            UpdateAnchor();
            lastAnchorX_ = pt.x;
            lastAnchorY_ = pt.y;
        }
    }

    ComPtr<IDXGISurface> backBuffer;
    ComPtr<ID2D1Bitmap1> target;
    if (FAILED(swapChain_->GetBuffer(0, IID_PPV_ARGS(&backBuffer))))
        return;

    D2D1_BITMAP_PROPERTIES1 bp{};
    bp.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
    bp.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
    bp.bitmapOptions = D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW;
    if (FAILED(d2dCtx_->CreateBitmapFromDxgiSurface(backBuffer.Get(), &bp, &target)))
        return;

    d2dCtx_->SetTarget(target.Get());
    d2dCtx_->BeginDraw();
    d2dCtx_->Clear(D2D1::ColorF(0, 0, 0, 0));

    bool animating = false;
    if (renderFn_)
    {
        const D2D1_SIZE_F sizeDip{
            static_cast<float>(width_) / dpiScale_,
            static_cast<float>(height_) / dpiScale_};
        animating = renderFn_(d2dCtx_.Get(), sizeDip);
    }

    if (FAILED(d2dCtx_->EndDraw()))
    {
        d2dCtx_->SetTarget(nullptr);
        return;
    }
    d2dCtx_->SetTarget(nullptr);

    swapChain_->Present(1, 0);
    dcomp_->Commit();

    if (animating && !animTimer_)
    {
        animTimer_ = true;
        SetTimer(hwnd_, kAnimTimerId, kAnimIntervalMs, nullptr);
    }
    else if (!animating && animTimer_)
    {
        animTimer_ = false;
        KillTimer(hwnd_, kAnimTimerId);
    }
}

// ==================== Window Proc ====================

LRESULT CALLBACK DCompOverlay::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    DCompOverlay* self = nullptr;
    if (msg == WM_NCCREATE)
    {
        const auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<DCompOverlay*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    else
    {
        self = reinterpret_cast<DCompOverlay*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (!self)
        return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg)
    {
    case WM_MOUSEACTIVATE:
        return MA_ACTIVATE;

    case WM_TIMER:
        if (wParam == kAnimTimerId)
            self->Render();
        return 0;

    case WM_DPICHANGED:
    {
        const UINT dpi = HIWORD(wParam);
        self->dpiScale_ = (dpi > 0) ? (dpi / 96.0f) : 1.0f;
        self->UpdateAnchor();
        self->RequestRender();
        return 0;
    }

    case WM_CAPTURECHANGED:
        if (self->inputFn_)
            self->inputFn_(hwnd, msg, wParam, lParam);
        return 0;

    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_MOUSEMOVE:
    case WM_MOUSELEAVE:
    case WM_MOUSEWHEEL:
    case WM_KEYDOWN:
        if (self->inputFn_ && self->inputFn_(hwnd, msg, wParam, lParam))
            return 0;
        if (msg == WM_KEYDOWN && self->host_)
            PostMessageW(self->host_, WM_KEYDOWN, wParam, lParam);
        return 0;

    case WM_ERASEBKGND:
        return 1;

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
