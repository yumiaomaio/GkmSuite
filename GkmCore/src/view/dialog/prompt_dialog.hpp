#pragma once

#include <d2d1.h>
#include <d2d1_1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <windows.h>

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>

using Microsoft::WRL::ComPtr;

class DCompOverlay;

// ==================== Variants & Props ====================

enum class DialogVariant
{
    Confirm,
    Single
};

struct PromptDialogProps
{
    DialogVariant variant = DialogVariant::Confirm;

    std::wstring title = L"照片删除";
    std::wstring message = L"要删除选中的照片吗？";
    std::wstring warning = L"删除的照片无法恢复";

    std::wstring cancelText = L"取消";
    std::wstring okText = L"确定";

    bool closeOnBackdrop = true;

    std::optional<float> width;
};

struct PromptDialogEvents
{
    std::function<void()> onConfirm;
    std::function<void()> onCancel;
    std::function<void()> onClose;
};

struct IDialogContent
{
    virtual ~IDialogContent() = default;

    // contentWidth excludes 50px horizontal padding on each side.
    virtual float MeasureHeight(IDWriteFactory* dwrite, float contentWidth) = 0;

    // contentRect origin already includes the 50px top padding.
    virtual void Draw(ID2D1RenderTarget* rt, D2D1_RECT_F contentRect) = 0;
};

// ==================== Layout Result ====================

struct DialogButtonLayout
{
    D2D1_RECT_F rect{};
    bool visible = false;
};

struct PromptDialogLayout
{
    D2D1_RECT_F dialog{};
    D2D1_RECT_F header{};
    D2D1_RECT_F body{};
    D2D1_RECT_F scrollViewport{};

    float scale = 1.0f;
    float width = 0.0f;
    float btnWidth = 0.0f;
    float btnHeight = 0.0f;
    float overhang = 0.0f;
    float pillH = 0.0f;
    float bodyHeight = 0.0f;

    DialogButtonLayout cancel;
    DialogButtonLayout ok;
    DialogButtonLayout single;
};

enum class DialogHitArea
{
    None,
    Backdrop,
    DialogBody,
    CancelButton,
    OkButton,
    SingleButton,
    ScrollArea,
    ScrollThumb
};

enum class PressedButton
{
    None,
    Cancel,
    Ok,
    Single
};

enum class DialogAnimState
{
    Hidden,
    Showing,
    Shown,
    Hiding
};

enum class BtnKind
{
    White,
    Orange
};

enum class BtnIcon
{
    None,
    X,
    Check
};

// ==================== PromptDialog ====================

class PromptDialog
{
public:
    explicit PromptDialog(HWND hostWindow);
    ~PromptDialog();

    void Show(const PromptDialogProps& props);
    void Hide();
    void SyncAnchor();
    void SetCustomContent(std::shared_ptr<IDialogContent> content);
    bool IsValid() const { return overlay_ != nullptr; }
    bool IsVisible() const { return state_ != DialogAnimState::Hidden; }

    void SetScaleOverride(std::optional<float> scale);
    float CurrentScale() const { return scale_; }

    static float EffWidth(const PromptDialogProps& p);
    static float EffBtnWidth(const PromptDialogProps& p);
    static float EffBtnHeight(const PromptDialogProps& p);

    PromptDialogProps props;
    PromptDialogEvents events;

private:
    struct ScrollbarMetrics
    {
        float trackTop = 0.0f;
        float trackH = 0.0f;
        float thumbTop = 0.0f;
        float thumbH = 0.0f;
        float maxThumbTop = 0.0f;
        D2D1_RECT_F thumbRect{};
        D2D1_RECT_F hitRect{};
    };

    bool Draw(ID2D1DeviceContext* rt, D2D1_SIZE_F target);
    bool HandleInput(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    void UpdateLayout(ID2D1DeviceContext* rt, D2D1_SIZE_F target);
    float ComputeDialogWidth(const PromptDialogProps& p, D2D1_SIZE_F area) const;
    float MeasureContentHeight(float contentWidth) const;
    PromptDialogLayout ComputeLayout(const PromptDialogProps& p, D2D1_SIZE_F area, float contentHeight) const;
    ScrollbarMetrics ComputeScrollbarMetrics() const;
    bool CanScroll() const { return maxScroll_ > 0.5f; }

    void EnsureBrushes(ID2D1DeviceContext* rt);
    void BuildGeometries();

    void DrawHeader(ID2D1DeviceContext* rt) const;
    void DrawBody(ID2D1DeviceContext* rt) const;
    void DrawScrollContent(ID2D1DeviceContext* rt);
    void DrawDefaultContent(ID2D1DeviceContext* rt, const D2D1_RECT_F& contentRect) const;
    void DrawButtons(ID2D1DeviceContext* rt);
    void DrawButton(ID2D1DeviceContext* rt, D2D1_RECT_F rect, BtnKind kind, BtnIcon icon,
                    IDWriteTextLayout* textLayout, bool hovered, bool pressed) const;

    DialogHitArea HitTest(D2D1_POINT_2F pt) const;

    bool OnLButtonDown(D2D1_POINT_2F pt);
    bool OnLButtonUp(D2D1_POINT_2F pt);
    bool OnMouseMove(D2D1_POINT_2F pt);
    bool OnMouseWheel(D2D1_POINT_2F pt, int wheelDelta);
    void OnMouseLeave();
    void ResetInteraction();

    uint64_t showGeneration_ = 0;
    ID2D1DeviceContext* lastRt_ = nullptr;
    float lastDpiScale_ = 0.0f;
    bool trackingMouse_ = false;

    DialogAnimState state_ = DialogAnimState::Hidden;
    std::chrono::steady_clock::time_point animStart_;
    float scale_ = 1.0f;
    float lastFontScale_ = 0.0f;
    std::optional<float> scaleOverride_;
    float scrollOffset_ = 0.0f;
    float maxScroll_ = 0.0f;
    float msgH_ = 0.0f;
    float warnH_ = 0.0f;
    DialogHitArea hoverArea_ = DialogHitArea::None;
    PressedButton pressed_ = PressedButton::None;
    bool draggingScroll_ = false;
    bool draggingThumb_ = false;
    float dragStartY_ = 0.0f;
    float dragStartScroll_ = 0.0f;
    bool layoutDirty_ = true;
    D2D1_SIZE_F lastTargetSize_{};

    std::unique_ptr<DCompOverlay> overlay_;
    ComPtr<ID2D1Factory1> d2d_;
    ComPtr<IDWriteFactory> dwrite_;
    std::shared_ptr<IDialogContent> customContent_;

    ComPtr<IDWriteTextFormat> fmtTitle_;
    ComPtr<IDWriteTextFormat> fmtMsg_;
    ComPtr<IDWriteTextFormat> fmtWarn_;
    ComPtr<IDWriteTextFormat> fmtBtn_;
    ComPtr<IDWriteTextLayout> titleLayout_;
    ComPtr<IDWriteTextLayout> msgLayout_;
    ComPtr<IDWriteTextLayout> warnLayout_;
    ComPtr<IDWriteTextLayout> cancelTextLayout_;
    ComPtr<IDWriteTextLayout> okTextLayout_;

    ComPtr<ID2D1SolidColorBrush> overlayBrush_;
    ComPtr<ID2D1SolidColorBrush> bodyBrush_;
    ComPtr<ID2D1LinearGradientBrush> headerGrad_;
    ComPtr<ID2D1SolidColorBrush> shineBrush_;
    ComPtr<ID2D1SolidColorBrush> titleBrush_;
    ComPtr<ID2D1SolidColorBrush> msgBrush_;
    ComPtr<ID2D1SolidColorBrush> warnBrush_;
    ComPtr<ID2D1SolidColorBrush> sparkLBrush_;
    ComPtr<ID2D1SolidColorBrush> sparkRBrush_;
    ComPtr<ID2D1SolidColorBrush> btnCancelTextBrush_;
    ComPtr<ID2D1SolidColorBrush> btnOkTextBrush_;
    ComPtr<ID2D1SolidColorBrush> iconCancelBrush_;
    ComPtr<ID2D1SolidColorBrush> iconOkBrush_;
    ComPtr<ID2D1SolidColorBrush> shadowLayers_[4];
    ComPtr<ID2D1SolidColorBrush> scrollThumbBrush_;
    ComPtr<ID2D1SolidColorBrush> hoverWashBrush_;
    ComPtr<ID2D1Layer> layer_;
    ComPtr<ID2D1StrokeStyle> roundStroke_;

    ComPtr<ID2D1PathGeometry> panelPath_;
    ComPtr<ID2D1PathGeometry> headerPath_;
    ComPtr<ID2D1PathGeometry> shinePath_;
    ComPtr<ID2D1PathGeometry> sparkLPath_;
    ComPtr<ID2D1PathGeometry> sparkRPath_;

    PromptDialogLayout layout_;
};
