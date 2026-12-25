#pragma once

#include "view/config/types.hpp"
#include "view/common/utils.hpp"
#include "view/common/morph_icon.hpp"

#include <d2d1_1.h>
#include <dwrite.h>
#include <windows.h>
#include <wrl/client.h>

#include <chrono>
#include <functional>
#include <string>
#include <vector>

namespace ConfigUI {
using Microsoft::WRL::ComPtr;

class ConfigView {
public:
    static constexpr float kCanvasWidth = 486.0f;
    static constexpr float kCanvasHeight = 708.0f;

    ConfigView(ID2D1Factory1* d2d, IDWriteFactory* dwrite);

    void SetCallbacks(ConfigCallbacks callbacks) { callbacks_ = std::move(callbacks); }
    void SetItems(const std::vector<SettingDefinition>& items);
    void SetLocale(Locale locale);
    void SetLightMode(bool lightMode);
    void TriggerToast(const std::wstring& message);
    void TriggerSectionHint();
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
        HeaderDrag,
        CloseBtn,
        ScrollThumb,
        SectionHeader,
        SectionMenuItem,
        BoolSwitch,
        SelectTrigger,
        SelectOptionItem,
        NumGrip,
        NumInput,
        SaveBtn,
        MenuFab,
        MenuItem,
        ModalCloseBtn,
        ModalBackdrop,
    };

    struct HitZone {
        ControlId id = ControlId::None;
        D2D1_RECT_F rect{};
        int index = -1;
        int subIndex = -1;
    };

    struct ItemLayout {
        int itemIndex = 0;
        bool startsSection = false;
        SettingSection section = SettingSection::GeneralWindow;
        float sectionTopY = 0.0f;     // In scroll content coordinates
        D2D1_RECT_F sectionHeaderRect{};
        float rowTopY = 0.0f;
        float titleBottomY = 0.0f;
        float descTopY = 0.0f;
        float rowBottomY = 0.0f;
        D2D1_RECT_F controlRect{};    // Content-space rect (y relative to contentTop)
        D2D1_RECT_F gripRect{};       // Content-space numeric scrub grip
        D2D1_RECT_F numInputRect{};   // Content-space numeric text rect
        ComPtr<IDWriteTextLayout> descLayout;
    };

    struct ItemRuntime {
        D2dUI::Spring boolSpring{};
        D2dUI::Spring gripSpring{};
        D2dUI::TextEditState edit{};
        bool scrubbing = false;
        float dragStartX = 0.0f;
        float lastDragX = 0.0f;
        float accumVal = 0.0f;
        bool didScrub = false;
    };

    struct ModalState {
        bool visible = false;
        std::wstring title;
        std::wstring message;
        D2D1_RECT_F boxRect{};
        D2D1_RECT_F closeBtnRect{};
    };

    void EnsureResources();
    void EnsureRenderTargetResources(ID2D1DeviceContext* dc, bool lightMode);
    void RebuildContentMetrics();
    void RebuildHitZones();
    const HitZone* HitTest(D2D1_POINT_2F pt) const;
    void UpdateHover(D2D1_POINT_2F pt);

    void ApplyScrollY(float nextY);
    void SetScrollY(float nextY);
    void ScrollBy(float deltaY);
    void OpenDropdown(int itemIndex);
    void CloseDropdown();
    void OpenSectionMenu(int sectionIdx);
    void CloseSectionMenu();
    void ScrollToSection(int sectionIdx);
    void SetMenuOpen(bool open);
    void ShowModal(const std::wstring& title, const std::wstring& message);
    void CloseModal();

    std::wstring FormatNumberItem(const SettingDefinition& item) const;
    void OnBoolToggled(int itemIndex, bool val);
    void OnSelectChosen(int itemIndex, int val);
    void ApplyNumericValue(int itemIndex, float val);
    void BeginNumberEdit(int itemIndex);
    void CommitNumberEdit(int itemIndex, bool blurAfter, bool notifyFocusLoss = true);
    void CancelNumberEdit(int itemIndex, bool notifyFocusLoss = true);
    void BlurAllNumberEdits(bool commit, bool notifyFocusLoss = true);
    int EditingItemIndex() const;
    bool HandleNumberKeyDown(WPARAM vk);
    bool HandleNumberChar(wchar_t ch);

    void RequestRender() const;
    void NotifyLayoutChanged() const;

    ID2D1Factory1* d2d_ = nullptr;
    IDWriteFactory* dwrite_ = nullptr;

    std::vector<SettingDefinition> items_;
    std::vector<ItemRuntime> runtimes_;
    std::vector<ItemLayout> itemLayouts_;
    std::vector<HitZone> hitZones_;
    ConfigCallbacks callbacks_{};
    std::function<void()> requestRender_;
    std::function<void()> onLayoutChanged_;

    Locale locale_ = Locale::Zh;
    bool lightMode_ = false;
    bool metricsDirty_ = true;

    float scrollY_ = 0.0f;
    float contentHeight_ = 0.0f;
    bool draggingScrollThumb_ = false;
    float scrollDragStartY_ = 0.0f;
    float scrollDragStartOffset_ = 0.0f;

    bool pendingWindowDrag_ = false;
    D2D1_POINT_2F dragDownPt_{};

    int openDropdownIdx_ = -1;
    D2D1_RECT_F dropdownRect_{};
    std::vector<D2D1_RECT_F> dropdownOptionRects_;

    int openSectionIdx_ = -1;
    D2D1_RECT_F sectionMenuRect_{};
    std::array<D2D1_RECT_F, kSectionCount> sectionMenuItemRects_{};
    std::array<int, kSectionCount> sectionCounts_{};
    std::array<float, kSectionCount> sectionScrollYs_{};

    bool scrollAnimActive_ = false;
    float scrollAnimFromY_ = 0.0f;
    float scrollAnimToY_ = 0.0f;
    std::chrono::steady_clock::time_point scrollAnimStart_{};

    int flashSectionIdx_ = -1;
    std::chrono::steady_clock::time_point flashSectionStart_{};

    bool sectionHintActive_ = false;
    std::chrono::steady_clock::time_point sectionHintStart_{};

    int activeScrubIdx_ = -1;

    bool menuOpen_ = false;
    D2D1_RECT_F menuRect_{};
    std::array<D2D1_RECT_F, 5> menuItemRects_{};

    ModalState modal_{};
    D2dUI::ToastOverlay toast_{};
    D2dUI::BrushCache brushCache_{};

    ControlId hoverId_ = ControlId::None;
    int hoverIndex_ = -1;
    int hoverSubIndex_ = -1;
    ControlId pressedId_ = ControlId::None;
    int pressedIndex_ = -1;

    D2D1_RECT_F cardRect_{};
    D2D1_RECT_F bodyCardRect_{};
    D2D1_RECT_F headerRect_{};
    D2D1_RECT_F headerTitleRect_{};
    D2D1_RECT_F closeBtnRect_{};
    D2D1_RECT_F scrollViewportRect_{};
    D2D1_RECT_F scrollThumbRect_{};
    D2D1_RECT_F bottomAreaRect_{};
    D2D1_RECT_F saveBtnRect_{};
    D2D1_RECT_F menuFabRect_{};
    D2D1_POINT_2F sparkRCenter_{};

    std::chrono::steady_clock::time_point lastTickTime_{};
    bool tickInitialized_ = false;

    HCURSOR cursorArrow_ = nullptr;
    HCURSOR cursorSizeWe_ = nullptr;
    HCURSOR cursorIBeam_ = nullptr;

    ComPtr<IDWriteTextFormat> fmtHeader15_5Bold_;
    ComPtr<IDWriteTextFormat> fmtSection14_5Bold_;
    ComPtr<IDWriteTextFormat> fmtRowTitle13_5Bold_;
    ComPtr<IDWriteTextFormat> fmtDesc11_5_;
    ComPtr<IDWriteTextFormat> fmtControl12_5Semi_;
    ComPtr<IDWriteTextFormat> fmtSelect12_5Semi_;
    ComPtr<IDWriteTextFormat> fmtSwitchTag9Bold_;
    ComPtr<IDWriteTextFormat> fmtSave15Bold_;
    ComPtr<IDWriteTextFormat> fmtMenu13Bold_;
    ComPtr<IDWriteTextFormat> fmtBadge10Bold_;
    ComPtr<IDWriteTextFormat> fmtModalTitle15Bold_;
    ComPtr<IDWriteTextFormat> fmtModalBody13_;
    ComPtr<IDWriteTextFormat> fmtToast12Semi_;

    ComPtr<ID2D1PathGeometry> geoStar_;
    ComPtr<ID2D1PathGeometry> geoHeader_;
    ComPtr<ID2D1PathGeometry> geoBody_;
    ComPtr<ID2D1PathGeometry> geoShine_;
    ComPtr<ID2D1PathGeometry> geoSparkL_;
    ComPtr<ID2D1PathGeometry> geoSparkR_;
    ComPtr<ID2D1PathGeometry> geoChevron_;
    ComPtr<ID2D1PathGeometry> geoCheck_;
    ComPtr<ID2D1StrokeStyle> roundStroke_;

    ID2D1DeviceContext* cachedDc_ = nullptr;
    bool cachedFadeLightMode_ = false;
    bool hasCachedFade_ = false;
    ComPtr<ID2D1Layer> headerLayer_;
    ComPtr<ID2D1Layer> bodyLayer_;
    ComPtr<ID2D1LinearGradientBrush> headerGrad_;
    ComPtr<ID2D1LinearGradientBrush> scrollFadeGrad_;
};

} // namespace ConfigUI
