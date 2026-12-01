#pragma once

#include "view/camera/types.hpp"
#include "view/common/morph_icon.hpp"

#include <d2d1_1.h>
#include <dwrite.h>
#include <windows.h>
#include <wrl/client.h>

#include <array>
#include <chrono>
#include <functional>
#include <string>
#include <vector>

namespace CameraUI {
using Microsoft::WRL::ComPtr;

class CameraControlsView {
public:
    static constexpr float kCanvasWidth = 460.0f;
    static constexpr float kCanvasHeight = 680.0f;

    CameraControlsView(ID2D1Factory1* d2d, IDWriteFactory* dwrite);

    void SetCallbacks(CameraCallbacks callbacks) { callbacks_ = std::move(callbacks); }
    void SetState(const CameraState& state);
    void TriggerEntrance();
    void SetRequestRenderCallback(std::function<void()> fn) { requestRender_ = std::move(fn); }
    void SetLayoutChangedCallback(std::function<void()> fn) { onLayoutChanged_ = std::move(fn); }

    bool Render(ID2D1DeviceContext* dc, D2D1_SIZE_F sizeDip);
    bool HandleInput(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, D2D1_POINT_2F ptDip);
    HCURSOR QueryCursor(D2D1_POINT_2F ptDip) const;
    void CollectHitRects(std::vector<D2D1_RECT_F>& outHitRects) const;
    void OnWindowDeactivated();

private:
    enum class ControlId {
        None = 0,
        CardDrag,
        TelemetryBtn,
        CloseBtn,
        NoclipToggle,
        ComboTrigger,
        ComboItem,
        SliderTrack,
        PushGrip,
        PushInput,
        ResetAxisBtn,
        SaveBtn,
        ResetAllBtn,
        ContextCloseItem,
    };

    struct HitZone {
        ControlId id = ControlId::None;
        D2D1_RECT_F rect{};
        int itemIndex = -1;
        std::wstring tooltip;
        bool tooltipBottom = false;
    };

    struct AxisControlRuntime {
        D2D1_RECT_F titleRect{};
        D2D1_RECT_F rateRect{};
        D2D1_RECT_F sliderRect{};
        D2D1_RECT_F bridgeRect{};
        D2D1_RECT_F pushBoxRect{};
        D2D1_RECT_F gripRect{};
        D2D1_RECT_F inputRect{};
        D2D1_RECT_F unitRect{};
        D2D1_RECT_F resetBtnRect{};

        D2dUI::TextEditState edit{};
        D2dUI::Spring gripSpring{};
        bool stage2Armed = false;
        bool scrubbing = false;
        bool didScrub = false;
        int pushDir = 0;
        float dragStartX = 0.0f;
        float currentDragX = 0.0f;
        double accumValue = 1.0;
    };

    void EnsureResources();
    void RebuildLayout();
    const HitZone* HitTest(D2D1_POINT_2F pt) const;
    void UpdateHover(D2D1_POINT_2F pt);
    void ShowTooltipForZone(const HitZone* zone);
    void HideTooltip();
    void TriggerToast(const std::wstring& message);
    void OpenContextMenu(D2D1_POINT_2F pt);
    void CloseContextMenu();
    void SetComboOpen(bool open);
    void DispatchCommand() const;
    void ApplyAxisScale(int axis, float value, bool syncEditText = true);
    void ApplyPresetSpeed(float speed);
    float SliderValueFromX(int axis, D2D1_RECT_F sliderRect, float xDip);
    float AxisValue(int axis) const;
    void SetAxisValueRaw(int axis, float value);
    int EditingAxisIndex() const;
    void BeginAxisEdit(int axis);
    void CommitAxisEdit(int axis, bool blur, bool notifyFocusLoss = true);
    void CancelAxisEdit(int axis, bool notifyFocusLoss = true);
    void BlurAllAxes(bool commit, bool notifyFocusLoss = true);
    bool HandleAxisKeyDown(WPARAM vk);
    bool HandleAxisChar(wchar_t ch);
    void DrawAxisRow(
        ID2D1DeviceContext* dc,
        ID2D1SolidColorBrush* br,
        int axis,
        const CameraThemePalette& pal,
        const CameraStrings& str,
        float breathPhase,
        std::chrono::steady_clock::time_point now) const;
    void RequestRender() const;
    void NotifyLayoutChanged() const;

    ID2D1Factory1* d2d_ = nullptr;
    IDWriteFactory* dwrite_ = nullptr;

    HCURSOR cursorArrow_ = nullptr;
    HCURSOR cursorSizeWe_ = nullptr;
    HCURSOR cursorIBeam_ = nullptr;

    CameraState state_{};
    CameraCallbacks callbacks_{};
    std::function<void()> requestRender_;
    std::function<void()> onLayoutChanged_;

    bool layoutDirty_ = true;
    bool comboOpen_ = false;
    int draggingSlider_ = -1;
    int scrubbingAxis_ = -1;
    int focusedSlider_ = -1;
    bool sliderPressArmed_ = false;
    bool scrubPressArmed_ = false;
    bool pendingDrag_ = false;
    D2D1_POINT_2F dragDownPt_{};

    ControlId hoverId_ = ControlId::None;
    int hoverItemIndex_ = -1;
    ControlId pressedId_ = ControlId::None;
    int pressedItemIndex_ = -1;

    D2D1_RECT_F cardRect_{};
    D2D1_RECT_F headerTitleRect_{};
    D2D1_RECT_F f8BadgeRect_{};
    D2D1_RECT_F noclipSectionTitleRect_{};
    D2D1_RECT_F noclipEnableLabelRect_{};
    D2D1_RECT_F noclipToggleRect_{};
    D2D1_RECT_F presetSectionTitleRect_{};
    D2D1_RECT_F comboTriggerRect_{};
    D2D1_RECT_F comboDropdownRect_{};
    D2D1_RECT_F axisSectionTitleRect_{};
    std::array<AxisControlRuntime, 4> axes_{};
    D2D1_RECT_F saveBtnRect_{};
    D2D1_RECT_F resetAllBtnRect_{};
    std::vector<HitZone> hitZones_;

    D2dUI::Spring toggleSpring_{};
    D2dUI::Spring chevronSpring_{};
    D2dUI::Spring comboDropSpring_{};
    SpeedPresetMorphIcon trigPresetMorph_{};
    std::array<SpeedPresetMorphIcon, 5> itemPresetMorphs_{};
    D2dUI::TooltipOverlay tooltip_{};
    D2dUI::ToastOverlay toast_{};
    D2dUI::ContextMenuOverlay contextMenu_{};
    D2dUI::BrushCache brushCache_{};
    std::chrono::steady_clock::time_point animOrigin_{};
    std::chrono::steady_clock::time_point lastTickTime_{};
    bool tickInitialized_ = false;

    ComPtr<IDWriteTextFormat> fmtTitle17Semi_;
    ComPtr<IDWriteTextFormat> fmtBadge11Semi_;
    ComPtr<IDWriteTextFormat> fmtSection12Semi_;
    ComPtr<IDWriteTextFormat> fmtLabel13_5_;
    ComPtr<IDWriteTextFormat> fmtLabel13Semi_;
    ComPtr<IDWriteTextFormat> fmtRate11_5_;
    ComPtr<IDWriteTextFormat> fmtCombo13_5Semi_;
    ComPtr<IDWriteTextFormat> fmtPushInput12Semi_;
    ComPtr<IDWriteTextFormat> fmtPushUnit11_;
    ComPtr<IDWriteTextFormat> fmtChevron10Semi_;
    ComPtr<IDWriteTextFormat> fmtAction13Semi_;
    ComPtr<IDWriteTextFormat> fmtAction13_;
    ComPtr<IDWriteTextFormat> fmtToast12Semi_;
    ComPtr<IDWriteTextFormat> fmtTooltip11_;
    ComPtr<IDWriteTextFormat> fmtMenu12_5_;

    ComPtr<ID2D1PathGeometry> geoTelemetry_;
    ComPtr<ID2D1PathGeometry> geoClose_;
    ComPtr<ID2D1PathGeometry> geoChevron_;
    ComPtr<ID2D1PathGeometry> geoCheck_;
    ComPtr<ID2D1PathGeometry> geoReset_;
    ComPtr<ID2D1StrokeStyle> roundStroke_;
};

} // namespace CameraUI
