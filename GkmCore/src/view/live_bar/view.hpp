#pragma once

#include "view/live_bar/types.hpp"
#include "view/common/morph_icon.hpp"

#include <d2d1_1.h>
#include <dwrite.h>
#include <windows.h>
#include <wrl/client.h>

#include <chrono>
#include <functional>
#include <string>
#include <vector>

namespace LiveBarUI {
using Microsoft::WRL::ComPtr;

using D2dUI::PlayPauseMorph;
using D2dUI::Spring;

class LiveBarView {
public:
    static constexpr float kCanvasRootWidth = 980.0f;
    static constexpr float kCanvasRootHeight = 460.0f;
    static constexpr float kCanvasInnerLeft = 30.0f;
    static constexpr float kCanvasInnerWidth = 920.0f;
    static constexpr float kWindowBottomOffsetDip = 22.0f;

    LiveBarView(ID2D1Factory1* d2d, IDWriteFactory* dwrite);

    void SetCallbacks(Callbacks callbacks) { callbacks_ = std::move(callbacks); }
    void SetState(const ViewState& state);
    const ViewState& State() const { return state_; }

    void OnWindowDeactivated();

    float BottomBandDip() const;

    bool Render(ID2D1DeviceContext* dc, D2D1_SIZE_F sizeDip);
    bool HandleInput(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, D2D1_POINT_2F ptDip);
    void CollectHitRects(std::vector<D2D1_RECT_F>& outHitRects) const;

    void SetRequestRenderCallback(std::function<void()> fn) { requestRender_ = std::move(fn); }
    void SetLayoutChangedCallback(std::function<void()> fn) { onLayoutChanged_ = std::move(fn); }

    bool IsEditingText() const;

private:
    enum class ControlId {
        None = 0,
        SchemeGrip,
        PlanABar,
        PlanASeekBar,
        PlanACloseBtn,
        PlanAFXBtn,
        PlanARewindBtn,
        PlanAPlayBtn,
        PlanAForwardBtn,
        PlanAStepBtn,
        PlanASSBtn,
        PlanAViewportBtn,
        PlanAPhotoBtn,
        FXFlyout,
        FXPinBtn,
        StepFlyout,
        StepPinBtn,
        SharedFlyout,
        SSSlider,
        StepMinusBtn,
        StepInputBox,
        StepPlusBtn,
        SSInputBox,
        PlanCBar,
        PlanCSeekBar,
        PlanCPlayBtn,
        PlanCRewindBtn,
        PlanCForwardBtn,
        PlanCStepBtn,
        PlanCFXBtn,
        PlanCSSBtn,
        PlanCViewportBtn,
        PlanCPhotoBtn,
        PlanCCloseBtn,
        PlanCCollapseBtn,
        OptionChip,
    };

    enum class ChipGroup {
        None = 0,
        Viewport,
        Effect,
        Supersampling,
        StepPreset,
        PhotoAspect,
        PhotoCrop,
        PhotoResolution,
    };

    struct ChipLayout {
        D2D1_RECT_F rect{};
        ChipGroup group = ChipGroup::None;
        double value = 0.0;
        double tolerance = 0.0;
        std::wstring label;
    };

    struct HitZone {
        ControlId id = ControlId::None;
        D2D1_RECT_F rect{};
        int chipIndex = -1;
        std::wstring tooltip;
        bool tooltipBottom = false;
        bool suppressTooltip = false;
    };

    struct FlyoutAnimState {
        bool open = false;
        float left = 0.0f;
        float targetLeft = 0.0f;
        float startLeft = 0.0f;
        float bottom = 136.0f;
        float width = 0.0f;
        float height = 0.0f;
        float opacity = 0.0f;
        float startOpacity = 0.0f;
        float targetOpacity = 0.0f;
        bool animatePos = false;
        std::chrono::steady_clock::time_point posStart{};
        std::chrono::steady_clock::time_point opacityStart{};
    };

    struct SeekBarAnim {
        bool hovered = false;
        bool dragging = false;
        float hoverT = 0.0f;
        float thumbScale = 1.0f;
        D2D1_RECT_F rect{};
        float thumbDiameter = 12.0f;
    };

    void EnsureResources();
    void RebuildLayout();
    void RelayoutFlyouts(int directKeyIndex);
    void ComputePlanALayout(std::vector<HitZone>& zones, std::vector<ChipLayout>& chips);
    void ComputePlanCLayout(std::vector<HitZone>& zones, std::vector<ChipLayout>& chips);
    void ComputeFlyoutMetrics(
        int flyoutIdx,
        float& outWidth,
        float& outHeight,
        float& outAnchorCenterX) const;
    void PopulateFlyoutZones(
        int flyoutIdx,
        std::vector<HitZone>& zones,
        std::vector<ChipLayout>& chips);

    void DrawPlanA(ID2D1DeviceContext* dc, const ThemePalette& pal);
    void DrawPlanC(ID2D1DeviceContext* dc, const ThemePalette& pal);
    void DrawSchemeGrip(ID2D1DeviceContext* dc, const D2D1_RECT_F& rect, const ThemePalette& pal);
    void DrawFlyoutPanel(ID2D1DeviceContext* dc, int flyoutIdx, const ThemePalette& pal);
    void DrawChipTroughAndRows(ID2D1DeviceContext* dc, D2D1_RECT_F troughRect, ChipGroup group, double currentVal, const ThemePalette& pal);
    void DrawSeekBar(ID2D1DeviceContext* dc, const SeekBarAnim& sb, double position, double duration, const ThemePalette& pal);
    void DrawWidePlayButton(ID2D1DeviceContext* dc, D2D1_RECT_F rect, const ThemePalette& pal, float alpha);
    void DrawCompactPlayButton(ID2D1DeviceContext* dc, D2D1_RECT_F rect, float alpha);
    void DrawSeekStepGlyph(ID2D1DeviceContext* dc, D2D1_RECT_F btnRect, float iconSize, bool isForward, D2D1_COLOR_F color);
    void DrawStepStepper(ID2D1DeviceContext* dc, D2D1_RECT_F troughRect, bool compact, const ThemePalette& pal, float alpha);
    void DrawSSInput(ID2D1DeviceContext* dc, D2D1_RECT_F boxRect, bool compact, const ThemePalette& pal, float alpha);
    void DrawNowPlayingWide(ID2D1DeviceContext* dc, D2D1_RECT_F rect);
    void DrawNowPlayingCompact(ID2D1DeviceContext* dc, D2D1_RECT_F rect, float alpha);
    void DrawSvgIcon(ID2D1DeviceContext* dc, ID2D1Geometry* geo, D2D1_RECT_F targetRect, float designSize, D2D1_COLOR_F color, float strokeWidth = 0.0f);

    void UpdateAnimations();
    void WakePlanC();
    void HideLiveTools();
    void ToggleLiveTool(LiveTool tool);
    void ClosePlanCTool();
    void NotifyLayoutChanged() const;
    void RequestRender() const;

    const HitZone* HitTest(D2D1_POINT_2F pt) const;
    void UpdateHover(D2D1_POINT_2F pt);
    void ShowTooltipForZone(const HitZone* zone);
    void HideTooltip();

    void FocusInput(bool isStepInput);
    void BlurInputs(bool commit, bool notifyFocusLoss = true);
    bool HandleInputKeyDown(WPARAM vk);
    bool HandleInputChar(wchar_t ch);
    void CommitStepInputText(bool clamp);
    void CommitSSInput(bool keepText);
    void SyncInputTextsFromState();

    double DisplayedTime() const;
    double SeekBarValueFromX(const SeekBarAnim& sb, float xDip, double maxVal) const;
    ID2D1SolidColorBrush* Brush(ID2D1DeviceContext* dc, D2D1_COLOR_F color);

    ID2D1Factory1* d2d_ = nullptr;
    IDWriteFactory* dwrite_ = nullptr;

    ViewState state_{};
    Callbacks callbacks_{};
    std::function<void()> requestRender_;
    std::function<void()> onLayoutChanged_;

    LiveTool cActiveTool_ = LiveTool::None;
    LiveTool sharedTool_ = LiveTool::None;
    bool isEffectOpen_ = false;
    bool isStepOpen_ = false;
    bool isEffectPinned_ = false;
    bool isStepPinned_ = false;
    std::array<FlyoutAnimState, 3> flyouts_{};

    bool cHovered_ = false;
    bool cDimmed_ = false;
    float cBarOpacity_ = 1.0f;
    float cBarOpacityStart_ = 1.0f;
    float cBarOpacityTarget_ = 1.0f;
    std::chrono::steady_clock::time_point cLastWakeTime_{};
    std::chrono::steady_clock::time_point cOpacityAnimStart_{};

    bool isSeeking_ = false;
    double seekPreviewTime_ = 0.0;
    SeekBarAnim mainSeekBar_{};
    SeekBarAnim ssSeekBar_{};
    bool ssDragging_ = false;

    ControlId hoverId_ = ControlId::None;
    int hoverChipIndex_ = -1;
    ControlId pressedId_ = ControlId::None;
    int pressedChipIndex_ = -1;
    float playBtnScale_ = 1.0f;

    bool pendingBarDrag_ = false;
    D2D1_POINT_2F dragDownPt_{};
    std::chrono::steady_clock::time_point lastBlankTapTime_{};
    D2D1_POINT_2F lastBlankTapPt_{};

    D2dUI::TextEditState stepEdit_{};
    D2dUI::TextEditState ssEdit_{};
    D2dUI::TooltipOverlay tooltip_{};
    D2dUI::BrushCache brushCache_{};
    PlayPauseMorph playMorph_{};
    Spring playMorphSpring_{};
    float pinFXAngle_ = 40.0f;
    float pinStepAngle_ = 40.0f;
    std::chrono::steady_clock::time_point lastTickTime_{};
    bool tickInitialized_ = false;

    bool layoutDirty_ = true;
    D2D1_RECT_F planABarRect_{};
    D2D1_RECT_F planCBarRect_{};
    D2D1_RECT_F planANowPlayingRect_{};
    D2D1_RECT_F planCNowPlayingRect_{};
    D2D1_RECT_F planCStepStepperRect_{};
    D2D1_RECT_F planAFlyoutStepStepperRect_{};
    D2D1_RECT_F planCSSInputRect_{};
    D2D1_RECT_F planAFlyoutSSInputRect_{};
    std::vector<HitZone> hitZones_;
    std::vector<ChipLayout> chips_;
    std::vector<D2D1_RECT_F> chipTroughRects_;

    ComPtr<IDWriteTextFormat> fmtYaHei11_;
    ComPtr<IDWriteTextFormat> fmtYaHei11_5_;
    ComPtr<IDWriteTextFormat> fmtYaHei11_5Center_;
    ComPtr<IDWriteTextFormat> fmtYaHei11_5SemiCenter_;
    ComPtr<IDWriteTextFormat> fmtYaHei12Center_;
    ComPtr<IDWriteTextFormat> fmtYaHei12Semi_;
    ComPtr<IDWriteTextFormat> fmtYaHei13Semi_;
    ComPtr<IDWriteTextFormat> fmtUI8_5Semi_;
    ComPtr<IDWriteTextFormat> fmtUI9_;
    ComPtr<IDWriteTextFormat> fmtUI9_5Semi_;
    ComPtr<IDWriteTextFormat> fmtUI10_;
    ComPtr<IDWriteTextFormat> fmtUI10Right_;
    ComPtr<IDWriteTextFormat> fmtUI11_;
    ComPtr<IDWriteTextFormat> fmtUI11Center_;
    ComPtr<IDWriteTextFormat> fmtUI11Semi_;
    ComPtr<IDWriteTextFormat> fmtUI11BoldCenter_;
    ComPtr<IDWriteTextFormat> fmtUI11_5_;
    ComPtr<IDWriteTextFormat> fmtUI11_5Center_;
    ComPtr<IDWriteTextFormat> fmtUI11_5Semi_;
    ComPtr<IDWriteTextFormat> fmtUI12_;
    ComPtr<IDWriteTextFormat> fmtUI12Center_;
    ComPtr<IDWriteTextFormat> fmtUI12Right_;
    ComPtr<IDWriteTextFormat> fmtUI12Semi_;
    ComPtr<IDWriteTextFormat> fmtUI13_;
    ComPtr<IDWriteTextFormat> fmtUI13Center_;
    ComPtr<IDWriteTextFormat> fmtUI17Semi_;
    std::array<ComPtr<IDWriteTextFormat>, 4> fmtSeekWide_;
    std::array<ComPtr<IDWriteTextFormat>, 4> fmtSeekCompact_;

    ComPtr<ID2D1Layer> planCLayer_;
    ID2D1DeviceContext* planCLayerDc_ = nullptr;

    ComPtr<ID2D1PathGeometry> geoViewport_;
    ComPtr<ID2D1PathGeometry> geoPhoto_;
    ComPtr<ID2D1PathGeometry> geoCloseC_;
    ComPtr<ID2D1PathGeometry> geoChevronRight_;
    ComPtr<ID2D1PathGeometry> geoPin_;
    ComPtr<ID2D1PathGeometry> geoBackward_;
    ComPtr<ID2D1PathGeometry> geoForward_;
    ComPtr<ID2D1StrokeStyle> roundStroke_;
};

} // namespace LiveBarUI
