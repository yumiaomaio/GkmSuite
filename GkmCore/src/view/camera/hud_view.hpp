#pragma once

#include "view/camera/types.hpp"
#include "view/common/morph_icon.hpp"

#include <d2d1_1.h>
#include <dwrite.h>
#include <windows.h>
#include <wrl/client.h>

#include <chrono>
#include <functional>
#include <string>
#include <vector>

namespace CameraUI {
using Microsoft::WRL::ComPtr;

class CameraHudView {
public:
    static constexpr float kCanvasWidth = 1080.0f;
    static constexpr float kCanvasHeight = 112.0f;

    CameraHudView(ID2D1Factory1* d2d, IDWriteFactory* dwrite);

    void SetCallbacks(CameraCallbacks callbacks) { callbacks_ = std::move(callbacks); }
    void SetState(const CameraState& state);
    void TriggerEntrance();
    void SetRequestRenderCallback(std::function<void()> fn) { requestRender_ = std::move(fn); }
    void SetLayoutChangedCallback(std::function<void()> fn) { onLayoutChanged_ = std::move(fn); }

    bool Render(ID2D1DeviceContext* dc, D2D1_SIZE_F sizeDip);
    bool HandleInput(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, D2D1_POINT_2F ptDip);
    void CollectHitRects(std::vector<D2D1_RECT_F>& outHitRects) const;
    void OnWindowDeactivated();

private:
    enum class ControlId {
        None = 0,
        PillDrag,
        ScaleBtn,
        PosGroupBtn,
        PosXBtn,
        PosZBtn,
        PosYBtn,
        RotGroupBtn,
        PitchBtn,
        YawBtn,
        RollBtn,
        LensGroupBtn,
        FocalBtn,
        GearBtn,
        NoclipBtn,
        TuneBtn,
        CloseBtn,
    };

    struct HitZone {
        ControlId id = ControlId::None;
        D2D1_RECT_F rect{};
        std::wstring tooltip;
    };

    struct FormattedCache {
        std::wstring posX;
        std::wstring posZ;
        std::wstring posY;
        std::wstring pitch;
        std::wstring yaw;
        std::wstring roll;
        std::wstring focal;
        std::wstring gearText;
        PresetType gearPreset = PresetType::Normal;
    };

    struct TooltipState {
        bool visible = false;
        std::wstring text;
        float anchorX = 0.0f;
        float anchorY = 0.0f;
        float opacity = 0.0f;
        std::chrono::steady_clock::time_point animStart{};
    };

    void EnsureResources();
    void RebuildLayout();
    FormattedCache BuildFormatted() const;
    const HitZone* HitTest(D2D1_POINT_2F pt) const;
    void UpdateHover(D2D1_POINT_2F pt);
    void ShowTooltipForZone(const HitZone* zone);
    void HideTooltip();
    void DispatchReset(CameraHost::ControlCommand cmd) const;
    void RequestRender() const;
    void NotifyLayoutChanged() const;

    ID2D1Factory1* d2d_ = nullptr;
    IDWriteFactory* dwrite_ = nullptr;

    CameraState state_{};
    FormattedCache formatted_{};
    CameraCallbacks callbacks_{};
    std::function<void()> requestRender_;
    std::function<void()> onLayoutChanged_;

    bool isLargeScale_ = false;
    bool layoutDirty_ = true;
    ControlId hoverId_ = ControlId::None;
    ControlId pressedId_ = ControlId::None;
    bool pendingDrag_ = false;
    D2D1_POINT_2F dragDownPt_{};

    D2D1_RECT_F pillRect_{};
    D2D1_RECT_F camBarRect_{};
    D2D1_RECT_F camLabelRect_{};
    D2D1_RECT_F posBadgeRect_{};
    D2D1_RECT_F lblXRect_{}, lblZRect_{}, lblY1Rect_{};
    D2D1_RECT_F rotBadgeRect_{};
    D2D1_RECT_F lblPRect_{}, lblY2Rect_{}, lblRRect_{};
    D2D1_RECT_F lensBadgeRect_{};
    D2D1_RECT_F bracketLRect_{}, gearIconRect_{}, gearValRect_{}, bracketRRect_{};
    D2D1_RECT_F noclipIconRect_{}, noclipBadgeRect_{};
    std::vector<float> dividerXs_;
    std::vector<HitZone> hitZones_;

    TooltipState tooltip_{};
    D2dUI::Spring noclipSpring_{};
    D2dUI::SvgMorph noclipMorph_{};
    SpeedPresetMorphIcon gearMorph_{};
    D2dUI::BrushCache brushCache_{};
    std::chrono::steady_clock::time_point lastTickTime_{};
    bool tickInitialized_ = false;

    ComPtr<IDWriteTextFormat> fmtCam_[2];
    ComPtr<IDWriteTextFormat> fmtBadge_[2];
    ComPtr<IDWriteTextFormat> fmtAxis_[2];
    ComPtr<IDWriteTextFormat> fmtMono_[2];
    ComPtr<IDWriteTextFormat> fmtGear_[2];
    ComPtr<IDWriteTextFormat> fmtNoclip_[2];
    ComPtr<IDWriteTextFormat> fmtTooltip_;

    ComPtr<ID2D1PathGeometry> geoTune_;
    ComPtr<ID2D1PathGeometry> geoClose_;
    ComPtr<ID2D1StrokeStyle> roundStroke_;
};

} // namespace CameraUI
