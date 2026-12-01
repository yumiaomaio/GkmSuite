#include "splash_screen.hpp"
#include "core/util/platform.hpp"
#include "core/util/log.hpp"
#include <d3d11.h>
#include <d2d1_1.h>
#include <dcomp.h>
#include <dwrite.h>
#include <algorithm>
#include <cmath>
#include <cwchar>
#include <wrl/client.h>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dcomp.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "dwrite.lib")

using Microsoft::WRL::ComPtr;

// {1feb6d69-4f66-4ab9-8845-bc5a11cd1736}
static constexpr GUID MY_CLSID_D2D1GaussianBlur = {
    0x1feb6d69, 0x4f66, 0x4ab9, { 0x88, 0x45, 0xbc, 0x5a, 0x11, 0xcd, 0x17, 0x36 }
};

static const wchar_t* OVERLAY_CLASS = L"GkmSplashScreen";

// ==================== State: COM Device Resources ====================

struct SplashScreen::State {
    int width = 0, height = 0;

    ComPtr<ID3D11Device>        d3d;
    ComPtr<IDXGIDevice>         dxgi;
    ComPtr<IDXGIAdapter>        adapter;
    ComPtr<IDXGIFactory2>       dxgiFactory;
    ComPtr<IDXGISwapChain1>     swapChain;
    ComPtr<ID2D1Factory1>       factory;
    ComPtr<ID2D1Device>         d2d;
    ComPtr<ID2D1DeviceContext>  d2dCtx;
    ComPtr<ID2D1Bitmap1>        d2dTarget;
    ComPtr<IDCompositionDevice> dcomp;
    ComPtr<IDCompositionTarget> compTarget;
    ComPtr<IDCompositionVisual> visual;
    ComPtr<IDWriteFactory>      writeFactory;
    ComPtr<IDWriteTextFormat>   textFormat;
    ComPtr<ID2D1PathGeometry>   unitTriangle;
    ComPtr<ID2D1Effect>         blurEffect;

    bool initD3D(int w, int h) {
        width = w; height = h;
        HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
            D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &d3d, nullptr, nullptr);
        if (FAILED(hr)) return false;
        if (FAILED(d3d.As(&dxgi))) return false;
        if (FAILED(dxgi->GetAdapter(&adapter))) return false;
        if (FAILED(adapter->GetParent(IID_PPV_ARGS(&dxgiFactory)))) return false;

        DXGI_SWAP_CHAIN_DESC1 scd = {};
        scd.Width        = static_cast<UINT>(w);
        scd.Height       = static_cast<UINT>(h);
        scd.Format       = DXGI_FORMAT_B8G8R8A8_UNORM;
        scd.SampleDesc.Count = 1;
        scd.BufferUsage  = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        scd.BufferCount  = 2;
        scd.Scaling      = DXGI_SCALING_STRETCH;
        scd.SwapEffect   = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        scd.AlphaMode    = DXGI_ALPHA_MODE_PREMULTIPLIED;

        hr = dxgiFactory->CreateSwapChainForComposition(d3d.Get(), &scd, nullptr, &swapChain);
        return SUCCEEDED(hr);
    }

    bool initD2D() {
        HRESULT hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, IID_PPV_ARGS(&factory));
        if (FAILED(hr)) return false;
        if (FAILED(factory->CreateDevice(dxgi.Get(), &d2d))) return false;
        if (FAILED(d2d->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &d2dCtx))) return false;

        DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                            reinterpret_cast<IUnknown**>(writeFactory.GetAddressOf()));

        if (writeFactory) {
            float fontSize = std::max(height * (24.0f / 1080.0f), 16.0f);
            writeFactory->CreateTextFormat(L"Segoe UI", nullptr,
                DWRITE_FONT_WEIGHT_BOLD, DWRITE_FONT_STYLE_NORMAL,
                DWRITE_FONT_STRETCH_NORMAL, fontSize, L"en-us", &textFormat);
            if (textFormat)
                textFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }

        if (SUCCEEDED(factory->CreatePathGeometry(&unitTriangle))) {
            ComPtr<ID2D1GeometrySink> sink;
            if (SUCCEEDED(unitTriangle->Open(&sink))) {
                sink->BeginFigure(D2D1::Point2F(0.0f, -0.9f), D2D1_FIGURE_BEGIN_FILLED);
                sink->AddLine(D2D1::Point2F(-1.0f, 0.9f));
                sink->AddLine(D2D1::Point2F(1.0f, 0.9f));
                sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                sink->Close();
            }
        }

        d2dCtx->CreateEffect(MY_CLSID_D2D1GaussianBlur, &blurEffect);
        return true;
    }

    bool initDComp(HWND hwnd) {
        HRESULT hr = DCompositionCreateDevice(dxgi.Get(), IID_PPV_ARGS(&dcomp));
        if (FAILED(hr)) return false;
        if (FAILED(dcomp->CreateTargetForHwnd(hwnd, TRUE, &compTarget))) return false;
        if (FAILED(dcomp->CreateVisual(&visual))) return false;
        if (FAILED(compTarget->SetRoot(visual.Get()))) return false;
        visual->SetContent(swapChain.Get());
        dcomp->Commit();
        return true;
    }
};

// ==================== WndProc ====================

LRESULT CALLBACK SplashScreen::WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}

// ==================== Start / Destroy ====================

bool SplashScreen::Start(int x, int y, int w, int h, COLORREF accentColor, float durationMs) {
    // Finished thread stays joinable until Destroy(), intentionally limiting playback to one per toggle.
    if (m_thread.joinable()) return false;
    durationMs = std::max(durationMs, 1000.0f);

    m_killFlag.store(false, std::memory_order_release);
    m_hwnd.store(nullptr, std::memory_order_release);

    std::promise<bool> readyPromise;
    auto readyFuture = readyPromise.get_future();

    m_thread = std::thread(&SplashScreen::ThreadProc, this, x, y, w, h, accentColor, durationMs, std::move(readyPromise));

    if (readyFuture.wait_for(std::chrono::seconds(2)) == std::future_status::ready) {
        readyFuture.get();
    }
    return m_hwnd.load(std::memory_order_acquire) != nullptr;
}

bool SplashScreen::Start(HWND hWnd, COLORREF accentColor, float durationMs) {
    RECT rc;
    if (!GetWindowMonitorRect(hWnd, rc)) return false;
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    return Start(rc.left, rc.top, w, h, accentColor, durationMs);
}

void SplashScreen::BringToTop() {
    HWND hwnd = m_hwnd.load(std::memory_order_acquire);
    if (hwnd && IsWindow(hwnd))
        SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

void SplashScreen::Destroy() {
    if (!m_thread.joinable()) return;
    m_killFlag.store(true, std::memory_order_release);
    m_thread.join();
    m_hwnd.store(nullptr, std::memory_order_release);
}

void SplashScreen::DetachForProcessExit() {
    m_killFlag.store(true, std::memory_order_release);
    if (m_thread.joinable()) {
        m_thread.detach();
    }
    m_hwnd.store(nullptr, std::memory_order_release);
}

// ==================== Render Helpers ====================

static void GetTriangleCenter(int row, int col, float baseSize, float entranceScale, float& outX, float& outY) {
    float W = baseSize * entranceScale;
    float H = (baseSize * 1.8f) * entranceScale;
    float colCenter = (row == 0 || row == 3) ? 2.0f : 3.0f;
    outX = (col - colCenter) * W;
    outY = (row - 1.5f) * H;
}

void SplashScreen::RenderFrame(State& s, COLORREF accentColor,
                               float progress, float globalOpacity,
                               float entranceScale, float entranceOpacity)
{
    if (!s.d2dCtx || !s.swapChain || !s.dcomp) return;

    struct Item { int row, col; bool isOuter; int animIndex; };
    static const Item items[] = {
        { 0, 0, true,  18 }, { 0, 1, true,  17 }, { 0, 2, true,  16 }, { 0, 3, true,  15 }, { 0, 4, true,  14 },
        { 1, 0, true,  1  }, { 1, 1, true,  2  }, { 1, 2, false, 6  }, { 1, 3, false, 5  }, { 1, 4, false, 4  }, { 1, 5, true,  13 }, { 1, 6, true,  12 },
        { 2, 0, true,  3  }, { 2, 1, true,  4  }, { 2, 2, false, 1  }, { 2, 3, false, 2  }, { 2, 4, false, 3  }, { 2, 5, true,  11 }, { 2, 6, true,  10 },
        { 3, 0, true,  5  }, { 3, 1, true,  6  }, { 3, 2, true,  7  }, { 3, 3, true,  8  }, { 3, 4, true,  9  }
    };

    float cx = s.width / 2.0f;
    float cy = s.height / 2.0f;
    float scaleFactor = s.height / 1080.0f;
    float baseSize = 32.0f * scaleFactor;
    const ULONGLONG nowMs = GetTickCount64();
    float timeSec = static_cast<float>(nowMs) / 1000.0f;

    float r = GetRValue(accentColor) / 255.0f;
    float g = GetGValue(accentColor) / 255.0f;
    float b = GetBValue(accentColor) / 255.0f;

    ComPtr<IDXGISurface> bb;
    ComPtr<ID2D1Bitmap1> target;
    if (SUCCEEDED(s.swapChain->GetBuffer(0, IID_PPV_ARGS(&bb)))) {
        D2D1_BITMAP_PROPERTIES1 bp = {};
        bp.pixelFormat.format    = DXGI_FORMAT_B8G8R8A8_UNORM;
        bp.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
        bp.bitmapOptions = D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW;
        s.d2dCtx->CreateBitmapFromDxgiSurface(bb.Get(), &bp, &target);
    }
    if (!target) return;

    s.d2dCtx->SetTarget(target.Get());
    s.d2dCtx->BeginDraw();

    float bgOpacity = globalOpacity * entranceOpacity;
    s.d2dCtx->Clear(D2D1::ColorF(0.07f, 0.07f, 0.08f, bgOpacity));

    ComPtr<ID2D1RadialGradientBrush> glowBrush;
    ComPtr<ID2D1GradientStopCollection> stops;
    D2D1_GRADIENT_STOP gs[2] = {
        { 0.0f, D2D1::ColorF(r, g, b, 0.25f) },
        { 1.0f, D2D1::ColorF(r, g, b, 0.0f) }
    };
    if (SUCCEEDED(s.d2dCtx->CreateGradientStopCollection(gs, 2, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP, &stops))) {
        s.d2dCtx->CreateRadialGradientBrush(
            D2D1::RadialGradientBrushProperties(D2D1::Point2F(0,0), D2D1::Point2F(0,0), 1, 1),
            stops.Get(), &glowBrush);
    }

    s.d2dCtx->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_ADD);
    for (const auto& item : items) {
        float xOff, yOff;
        GetTriangleCenter(item.row, item.col, baseSize, entranceScale, xOff, yOff);
        float x = cx + xOff;
        float y = cy + yOff;

        float delay = item.isOuter ? (-item.animIndex / 18.0f) : (-item.animIndex / 6.0f);
        float phase = fmodf(timeSec + delay, 1.0f);
        if (phase < 0) phase += 1.0f;
        float op = (phase <= 0.3f)
            ? 0.1f + 0.9f * (phase / 0.3f)
            : 1.0f - 0.9f * ((phase - 0.3f) / 0.7f);
        float finalOp = op * globalOpacity * entranceOpacity;

        if (finalOp > 0.05f && glowBrush) {
            float rGlow = baseSize * 2.2f * (0.4f + 0.6f * op) * entranceScale;
            glowBrush->SetOpacity(finalOp * 0.7f);
            s.d2dCtx->SetTransform(D2D1::Matrix3x2F::Scale(rGlow, rGlow)
                * D2D1::Matrix3x2F::Translation(x, y));
            s.d2dCtx->FillEllipse(D2D1::Ellipse(D2D1::Point2F(0,0), 1, 1), glowBrush.Get());
        }
    }
    s.d2dCtx->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_SOURCE_OVER);
    s.d2dCtx->SetTransform(D2D1::Matrix3x2F::Identity());

    ComPtr<ID2D1SolidColorBrush> solidBrush;
    s.d2dCtx->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &solidBrush);

    for (const auto& item : items) {
        bool isUp = (item.row < 2) ? (item.col % 2 == 0) : (item.col % 2 != 0);

        float xOff, yOff;
        GetTriangleCenter(item.row, item.col, baseSize, entranceScale, xOff, yOff);
        float x = cx + xOff;
        float y = cy + yOff;

        float delay = item.isOuter ? (-item.animIndex / 18.0f) : (-item.animIndex / 6.0f);
        float phase = fmodf(timeSec + delay, 1.0f);
        if (phase < 0) phase += 1.0f;
        float op = (phase <= 0.3f)
            ? 0.1f + 0.9f * (phase / 0.3f)
            : 1.0f - 0.9f * ((phase - 0.3f) / 0.7f);
        float finalOp = op * globalOpacity * entranceOpacity;

        if (solidBrush) {
            solidBrush->SetColor(D2D1::ColorF(r, g, b, finalOp));
            D2D1::Matrix3x2F t = D2D1::Matrix3x2F::Identity();
            if (!isUp)
                t = D2D1::Matrix3x2F::Rotation(180.0f);
            s.d2dCtx->SetTransform(t * D2D1::Matrix3x2F::Scale(baseSize * entranceScale, baseSize * entranceScale)
                * D2D1::Matrix3x2F::Translation(x, y));
            s.d2dCtx->FillGeometry(s.unitTriangle.Get(), solidBrush.Get());
        }
    }
    s.d2dCtx->SetTransform(D2D1::Matrix3x2F::Identity());

    if (s.writeFactory && s.textFormat) {
        float textOp = (0.5f + 0.5f * sinf(static_cast<float>(nowMs) * 0.006f)) * globalOpacity * entranceOpacity;
        ComPtr<ID2D1SolidColorBrush> textBrush;
        s.d2dCtx->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::White, textOp), &textBrush);
        if (textBrush) {
            wchar_t msg[64];
            swprintf_s(msg, L"LOADING... %d%%", static_cast<int>(progress * 100.0f));
            D2D1_RECT_F textRect = {
                cx - 300.0f * scaleFactor,
                cy + 130.0f * scaleFactor * entranceScale,
                cx + 300.0f * scaleFactor,
                cy + 170.0f * scaleFactor * entranceScale
            };
            s.textFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            s.d2dCtx->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
            s.d2dCtx->DrawText(msg, static_cast<UINT32>(wcslen(msg)), s.textFormat.Get(), &textRect, textBrush.Get());
            s.d2dCtx->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_DEFAULT);
        }
    }

    s.d2dCtx->EndDraw();
    s.d2dCtx->SetTarget(nullptr);

    s.swapChain->Present(1, 0);
    s.dcomp->Commit();
}

// ==================== ThreadProc ====================

void SplashScreen::ThreadProc(int x, int y, int w, int h, COLORREF accentColor, float durationMs, std::promise<bool> readyPromise) {
    WNDCLASSW wc = {};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.lpszClassName = OVERLAY_CLASS;
    RegisterClassW(&wc);

    HWND hwnd = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP,
        OVERLAY_CLASS, L"",
        WS_POPUP | WS_VISIBLE,
        x, y, w, h,
        nullptr, nullptr, wc.hInstance, nullptr);
    if (!hwnd) {
        readyPromise.set_value(false);
        return;
    }

    SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);

    State s;
    if (!s.initD3D(w, h) || !s.initD2D() || !s.initDComp(hwnd)) {
        readyPromise.set_value(false);
        DestroyWindow(hwnd);
        return;
    }

    m_hwnd.store(hwnd, std::memory_order_release);

    RenderFrame(s, accentColor, 0.0f, 1.0f, 1.0f, 1.0f);
    readyPromise.set_value(true);

    ULONGLONG loadingStart = GetTickCount64();
    ULONGLONG fadeStart = 0;
    bool isLoading = true;
    bool isFading = false;

    while (!m_killFlag.load(std::memory_order_acquire)) {
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                m_killFlag.store(true, std::memory_order_release);
                break;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (m_killFlag.load(std::memory_order_acquire)) break;

        const ULONGLONG now = GetTickCount64();
        const ULONGLONG elapsed = now - loadingStart;

        float progress = 0.0f;
        float globalOpacity = 1.0f;
        float entranceScale = 1.0f;
        float entranceOpacity = 1.0f;

        if (isLoading) {
            progress = static_cast<float>(elapsed) / durationMs;
            if (progress >= 1.0f) {
                progress = 1.0f;
                isLoading = false;
                isFading = true;
                fadeStart = now;
            }
        }

        if (isFading) {
            progress = 1.0f;
            const float fadeElapsed = static_cast<float>(now - fadeStart);
            if (fadeElapsed >= 500.0f)
                break;
            globalOpacity = 1.0f - fadeElapsed / 500.0f;
        }

        RenderFrame(s, accentColor, progress, globalOpacity, entranceScale, entranceOpacity);
        Sleep(16);
    }

    log_write<true>(L"[splash] Animation ended (killFlag={})\n",
                    static_cast<int>(m_killFlag.load(std::memory_order_acquire)));
    m_hwnd.store(nullptr, std::memory_order_release);
    DestroyWindow(hwnd);
}
