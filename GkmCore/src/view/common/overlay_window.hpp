#pragma once

#include <d2d1_1.h>
#include <d3d11.h>
#include <dwrite.h>
#include <windows.h>
#include <wrl/client.h>

#include <chrono>
#include <functional>
#include <vector>

namespace D2dUI {
using Microsoft::WRL::ComPtr;

enum class AnchorMode {
    BottomCenter,
    TopCenter,
    RightCenter,
    Center,
};

class DCompHudWindow {
public:
    using RenderFn = std::function<bool(ID2D1DeviceContext* dc, D2D1_SIZE_F sizeDip)>;
    using InputFn = std::function<bool(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, D2D1_POINT_2F ptDip)>;
    using CursorFn = std::function<HCURSOR(D2D1_POINT_2F ptDip)>;

    ~DCompHudWindow();

    bool Create(
        HWND hostWindow,
        const wchar_t* className,
        const wchar_t* title,
        int widthDip,
        int heightDip,
        int bottomOffsetDip,
        bool noActivate = true);
    void SetAnchor(AnchorMode mode, int primaryOffsetDip, int secondaryOffsetDip = 0);

    void SetBottomOffsetProvider(std::function<int()> provider) { bottomOffsetProvider_ = std::move(provider); }
    void Destroy();

    void Show();
    void Hide();
    bool IsVisible() const { return visible_; }

    void RequestRender();
    void Reanchor(bool force = false);
    void StartDrag();
    void SetTemporaryActivatable(bool enable);
    void SetAlwaysClickThrough(bool enable);
    void SetHitRectsDip(const std::vector<D2D1_RECT_F>& hitRectsDip);
    void SyncZOrder();

    void SetRenderCallback(RenderFn fn) { renderFn_ = std::move(fn); }
    void SetInputCallback(InputFn fn) { inputFn_ = std::move(fn); }
    void SetCursorCallback(CursorFn fn) { cursorFn_ = std::move(fn); }
    void SetDeactivatedCallback(std::function<void()> fn) { onDeactivated_ = std::move(fn); }
    void SetClosedCallback(std::function<void()> fn) { onClosed_ = std::move(fn); }

    ID2D1Factory1* Factory() const { return d2dFactory_.Get(); }
    IDWriteFactory* DWrite() const { return dwrite_.Get(); }
    float DpiScale() const { return dpi_ / 96.0f; }
    HWND Hwnd() const { return hwnd_; }
    HANDLE AnimTimerHandle() const { return animWaitTimer_; }
    void TickAnimation() { Render(); }

private:
    struct RectPx {
        int left = 0;
        int top = 0;
        int right = 0;
        int bottom = 0;
    };

    static LRESULT CALLBACK StaticWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    bool InitPipeline();
    bool EnsureSurface();
    void ReleaseSurface();
    void Render();
    void UpdateAnimTimer(bool animating);

    void SetClickThrough(bool enable);
    void RebuildHitRectsPx();
    RectPx ContentBoundsPx() const;
    RECT ResolveMonitorClampRect(HMONITOR mon) const;
    bool ApplyDpi(UINT nextDpi, bool reanchor);
    bool SyncDpi(bool reanchor);
    void EnsureVisibleOnScreen();
    bool IsPointInHitRects(POINT clientPt) const;
    void UpdateClickThroughAtCursor();
    void EndDrag();
    void FlushDragPosition();
    bool IsAppForeground() const;
    D2D1_POINT_2F ClientPxToDip(LPARAM lParam) const;

    HWND hwnd_ = nullptr;
    HWND host_ = nullptr;
    UINT dpi_ = 96;
    AnchorMode anchorMode_ = AnchorMode::BottomCenter;
    int widthDip_ = 980;
    int heightDip_ = 460;
    int bottomOffsetDip_ = -22;
    std::function<int()> bottomOffsetProvider_;
    int rightOffsetDip_ = 0;
    int topInsetDip_ = 0;
    int widthPx_ = 980;
    int heightPx_ = 460;

    bool noActivate_ = true;
    bool alwaysClickThrough_ = false;
    bool visible_ = false;
    bool hasCustomPosition_ = false;
    bool clickThrough_ = false;
    bool trackingMouse_ = false;
    bool isDragging_ = false;
    bool tempActivatable_ = false;
    bool selfDeactivating_ = false;
    bool animTimerActive_ = false;
    bool deferredRender_ = false;
    bool deferredRenderTimerActive_ = false;
    bool dragFlushTimerActive_ = false;
    bool hasPendingDragPos_ = false;
    bool hitPollActive_ = false;
    bool renderQueued_ = false;

    POINT lastPollCursor_{LONG_MIN, LONG_MIN};
    POINT dragStartCursorPx_{};
    POINT dragStartWindowPx_{};
    POINT pendingDragPos_{};
    std::chrono::steady_clock::time_point lastRenderTime_{};
    std::chrono::steady_clock::time_point lastDragMoveTime_{};

    std::vector<D2D1_RECT_F> hitRectsDip_;
    std::vector<RectPx> hitRectsPx_;

    ComPtr<ID3D11Device> d3d_;
    ComPtr<ID3D11DeviceContext> d3dCtx_;
    ComPtr<IDXGIDevice> dxgi_;
    ComPtr<ID3D11Texture2D> rtTex_;
    ComPtr<ID3D11Texture2D> stageTex_;
    ComPtr<ID2D1Bitmap1> targetBmp_;
    HANDLE animWaitTimer_ = nullptr;
    ComPtr<ID2D1Factory1> d2dFactory_;
    ComPtr<ID2D1Device> d2dDevice_;
    ComPtr<ID2D1DeviceContext> d2dCtx_;
    ComPtr<IDWriteFactory> dwrite_;

    HDC memDc_ = nullptr;
    HBITMAP dib_ = nullptr;
    HGDIOBJ oldBmp_ = nullptr;
    void* dibBits_ = nullptr;
    int surfaceW_ = 0;
    int surfaceH_ = 0;

    RenderFn renderFn_;
    InputFn inputFn_;
    CursorFn cursorFn_;
    std::function<void()> onDeactivated_;
    std::function<void()> onClosed_;
};

} // namespace D2dUI
