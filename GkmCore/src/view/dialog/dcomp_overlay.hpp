#pragma once

#include <d2d1_1.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <functional>

using Microsoft::WRL::ComPtr;

class DCompOverlay
{
public:
    // Return true while animating to keep the internal 16ms redraw timer active.
    using RenderFn = std::function<bool(ID2D1DeviceContext* dc, D2D1_SIZE_F sizeDip)>;
    // Return true if consumed; unconsumed WM_KEYDOWN is forwarded to the host.
    using InputFn = std::function<bool(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)>;

    ~DCompOverlay();

    bool Create(HWND owner, const wchar_t* className, const wchar_t* title);
    void Destroy();

    void SetRenderCallback(RenderFn fn) { renderFn_ = std::move(fn); }
    void SetInputCallback(InputFn fn) { inputFn_ = std::move(fn); }

    void Show();
    void Hide();
    bool IsVisible() const { return visible_; }

    void RequestRender();

    ID2D1Factory1* Factory() const { return d2dFactory_.Get(); }
    IDWriteFactory* DWrite() const { return dwrite_.Get(); }
    float DpiScale() const { return dpiScale_; }
    HWND Hwnd() const { return hwnd_; }

private:
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    bool InitPipeline(int w, int h);
    void UpdateAnchor();
    void Render();

    HWND hwnd_ = nullptr;
    HWND host_ = nullptr;

    ComPtr<ID3D11Device> d3d_;
    ComPtr<IDXGIDevice> dxgi_;
    ComPtr<IDXGIAdapter> adapter_;
    ComPtr<IDXGIFactory2> dxgiFactory_;
    ComPtr<IDXGISwapChain1> swapChain_;
    ComPtr<ID2D1Factory1> d2dFactory_;
    ComPtr<ID2D1Device> d2dDevice_;
    ComPtr<ID2D1DeviceContext> d2dCtx_;
    ComPtr<IDCompositionDevice> dcomp_;
    ComPtr<IDCompositionTarget> compTarget_;
    ComPtr<IDCompositionVisual> visual_;
    ComPtr<IDWriteFactory> dwrite_;

    int width_ = 0, height_ = 0;
    int lastAnchorX_ = 0, lastAnchorY_ = 0;
    float dpiScale_ = 1.0f;
    bool visible_ = false;
    bool animTimer_ = false;
    UINT_PTR timerId_ = 0;

    RenderFn renderFn_;
    InputFn inputFn_;
};
