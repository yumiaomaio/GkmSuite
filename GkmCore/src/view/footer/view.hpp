#pragma once

#include "view/footer/types.hpp"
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

namespace FooterUI {
using Microsoft::WRL::ComPtr;

class FooterView {
public:
    static constexpr float kCanvasWidth = 460.0f;
    static constexpr float kCanvasHeight = 460.0f;

    FooterView(ID2D1Factory1* d2d, IDWriteFactory* dwrite);

    void SetCallbacks(FooterCallbacks callbacks) { callbacks_ = std::move(callbacks); }
    void SetState(const FooterState& state);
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
        EnableToggle,
        CloseBtn,
        TabBtn,
        GroupResetBtn,
        SliderResetBtn,
        SliderTrack,
        StepperPill,
        StepperInput,
        StepperSpinUp,
        StepperSpinDown,
        SaveBtn,
        ResetAllBtn,
        ContextCloseItem,
    };

    struct HitZone {
        ControlId id = ControlId::None;
        D2D1_RECT_F rect{};
        int index = -1;
        std::wstring tooltip;
        bool tooltipBottom = false;
    };

    struct SliderSpec {
        std::wstring label;
        float value = 0.0f;
        float defaultValue = 0.0f;
        float minValue = 0.0f;
        float maxValue = 1.0f;
        float step = 0.01f;
        float largeStep = 0.05f;
        int fieldIndex = 0; // 0:gather, 1:scale, 2:leftScale, 3:rightScale
    };

    struct StepperSpec {
        std::wstring label;
        float value = 0.0f;
        float defaultValue = 0.0f;
        float minValue = -500.0f;
        float maxValue = 500.0f;
        float step = 10.0f;
        float fastStep = 50.0f;
        float preciseStep = 1.0f;
        int fieldIndex = 0; // 0:gap, 1:y, 2:leftX, 3:leftY, 4:rightX, 5:rightY
    };

    struct StepperRuntime {
        D2D1_RECT_F rect{};
        D2D1_RECT_F pillRect{};
        D2D1_RECT_F inputRect{};
        D2D1_RECT_F spinUpRect{};
        D2D1_RECT_F spinDownRect{};
        float dividerX = 0.0f;

        D2dUI::Spring pillSpring{};
        bool scrubbing = false;
        int pushDir = 0; // -1, 0, 1
        float dragStartX = 0.0f;
        float lastDragX = 0.0f;
        float accumValue = 0.0f;
        bool didScrub = false;

        D2dUI::TextEditState edit{};

        bool spinHolding = false;
        int spinDir = 0;
        bool spinShift = false;
        bool spinCtrl = false;
        std::chrono::steady_clock::time_point spinHoldStart{};
        std::chrono::steady_clock::time_point spinLastRepeat{};
    };

    void EnsureResources();
    void BuildTabDescriptors();
    void RebuildLayout();
    const HitZone* HitTest(D2D1_POINT_2F pt) const;
    void UpdateHover(D2D1_POINT_2F pt);
    void ShowTooltipForZone(const HitZone* zone);
    void HideTooltip();
    void TriggerToast(const std::wstring& message);
    void OpenContextMenu(D2D1_POINT_2F pt);
    void CloseContextMenu();

    float ReadSliderField(int fieldIndex) const;
    void WriteSliderField(int fieldIndex, float value);
    float ReadStepperField(int fieldIndex) const;
    void WriteStepperField(int fieldIndex, float value);

    void DispatchChange() const;
    void ResetActiveGroup();
    float SliderValueFromX(int sliderIdx, float xDip) const;
    void ApplySliderValue(int sliderIdx, float val);
    void StepStepperBy(int stepperIdx, float delta, bool requestRender = true);
    float ActiveStepperStep(int stepperIdx, bool shift, bool ctrl) const;

    void BeginStepperEdit(int idx);
    void CommitStepperEdit(int idx, bool blurAfter, bool notifyFocusLoss = true);
    void CancelStepperEdit(int idx, bool notifyFocusLoss = true);
    void BlurAllSteppers(bool commit, bool notifyFocusLoss = true);
    bool HandleStepperKeyDown(WPARAM vk);
    bool HandleStepperChar(wchar_t ch);
    int EditingStepperIndex() const;

    void DrawNumericStepper(
        ID2D1DeviceContext* dc,
        ID2D1SolidColorBrush* br,
        int idx,
        const D2dUI::AccentPalette& pal,
        const FooterStrings& str,
        std::chrono::steady_clock::time_point now) const;

    void RequestRender() const;
    void NotifyLayoutChanged() const;

    ID2D1Factory1* d2d_ = nullptr;
    IDWriteFactory* dwrite_ = nullptr;

    FooterState state_{};
    FooterCallbacks callbacks_{};
    std::function<void()> requestRender_;
    std::function<void()> onLayoutChanged_;

    FooterTab activeTab_ = FooterTab::Global;
    bool layoutDirty_ = true;
    int draggingSlider_ = -1;
    int focusedSlider_ = -1;
    int activeScrubStepper_ = -1;
    bool pendingDrag_ = false;
    D2D1_POINT_2F dragDownPt_{};

    ControlId hoverId_ = ControlId::None;
    int hoverIndex_ = -1;
    ControlId pressedId_ = ControlId::None;
    int pressedIndex_ = -1;

    std::vector<SliderSpec> activeSliders_;
    std::vector<StepperSpec> activeSteppers_;
    std::array<StepperRuntime, 2> steppers_{};

    D2D1_RECT_F cardRect_{};
    D2D1_RECT_F headerTitleRect_{};
    D2D1_RECT_F f6BadgeRect_{};
    D2D1_RECT_F dirtyPillRect_{};
    D2D1_RECT_F enableLabelRect_{};
    D2D1_RECT_F enableToggleRect_{};
    D2D1_RECT_F segTrackRect_{};
    std::array<D2D1_RECT_F, 3> tabRects_{};
    std::array<float, 3> tabLabelWidths_{};
    D2D1_RECT_F groupResetBtnRect_{};
    D2D1_RECT_F tabBodyRect_{};
    std::array<D2D1_RECT_F, 2> sliderTitleRects_{};
    std::array<D2D1_RECT_F, 2> sliderBadgeRects_{};
    std::array<D2D1_RECT_F, 2> sliderRects_{};
    D2D1_RECT_F fineTuneSubheaderRect_{};
    D2D1_RECT_F saveBtnRect_{};
    D2D1_RECT_F resetAllBtnRect_{};
    std::vector<HitZone> hitZones_;

    D2dUI::Spring toggleSpring_{};
    D2dUI::TooltipOverlay tooltip_{};
    D2dUI::ToastOverlay toast_{};
    D2dUI::ContextMenuOverlay contextMenu_{};
    D2dUI::BrushCache brushCache_{};
    std::chrono::steady_clock::time_point lastTickTime_{};
    bool tickInitialized_ = false;

    HCURSOR cursorArrow_ = nullptr;
    HCURSOR cursorSizeWe_ = nullptr;
    HCURSOR cursorIBeam_ = nullptr;

    ComPtr<IDWriteTextFormat> fmtTitle17Semi_;
    ComPtr<IDWriteTextFormat> fmtBadge11Semi_;
    ComPtr<IDWriteTextFormat> fmtDirty10Semi_;
    ComPtr<IDWriteTextFormat> fmtEnable11_5_;
    ComPtr<IDWriteTextFormat> fmtTab12Semi_;
    ComPtr<IDWriteTextFormat> fmtGroupReset11_5_;
    ComPtr<IDWriteTextFormat> fmtLabel13Semi_;
    ComPtr<IDWriteTextFormat> fmtResetBadge11_5Semi_;
    ComPtr<IDWriteTextFormat> fmtSubheader11_;
    ComPtr<IDWriteTextFormat> fmtPillLabel11_5Semi_;
    ComPtr<IDWriteTextFormat> fmtStepperInput13_;
    ComPtr<IDWriteTextFormat> fmtUnit11_;
    ComPtr<IDWriteTextFormat> fmtAction13Semi_;
    ComPtr<IDWriteTextFormat> fmtAction13_;
    ComPtr<IDWriteTextFormat> fmtToast12Semi_;
    ComPtr<IDWriteTextFormat> fmtTooltip11_;
    ComPtr<IDWriteTextFormat> fmtMenu12_5_;

    ComPtr<ID2D1PathGeometry> geoClose_;
    ComPtr<ID2D1PathGeometry> geoSpinUp_;
    ComPtr<ID2D1PathGeometry> geoSpinDown_;
    ComPtr<ID2D1StrokeStyle> roundStroke_;
};

} // namespace FooterUI
