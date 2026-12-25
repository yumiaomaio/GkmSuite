#pragma once

#include "view/common/morph_icon.hpp"
#include "view/plugin_panel/types.hpp"

#include <d2d1_1.h>
#include <dwrite.h>
#include <windows.h>
#include <wrl/client.h>

#include <chrono>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace PluginPanelUI {
using Microsoft::WRL::ComPtr;

class PluginPanelView {
public:
    static constexpr float kCanvasWidth = 460.0f;
    static constexpr float kCanvasHeight = 468.0f;

    PluginPanelView(ID2D1Factory1* d2d, IDWriteFactory* dwrite);

    void SetCallbacks(PluginPanelCallbacks callbacks) { callbacks_ = std::move(callbacks); }
    void SetState(const PluginPanelState& state);
    void SetStatus(const PluginStatus& status);
    void SetTheme(AccentTheme theme);
    void SetLocale(Locale locale);
    void SetRequestRenderCallback(std::function<void()> fn) { requestRender_ = std::move(fn); }
    void SetLayoutChangedCallback(std::function<void()> fn) { onLayoutChanged_ = std::move(fn); }
    void TriggerToast(const std::wstring& message);

    bool Render(ID2D1DeviceContext* dc, D2D1_SIZE_F sizeDip);
    bool HandleInput(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, D2D1_POINT_2F ptDip);
    HCURSOR QueryCursor(D2D1_POINT_2F ptDip) const;
    void CollectHitRects(std::vector<D2D1_RECT_F>& outHitRects) const;
    void CommitPendingEdits();
    void OnWindowDeactivated();

private:
    enum class ControlId {
        None = 0,
        CardDrag,
        PluginSwitcherTrigger,
        PluginSwitcherItem,
        PluginSwitcherBackdrop,
        MasterToggle,
        InfoBtn,
        CloseBtn,
        TabBtn,
        ToggleRow,
        TagPill,
        SelectSegOption,
        DropdownTrigger,
        DropdownItem,
        DropdownBackdrop,
        SliderTrack,
        SliderResetBadge,
        StepperMinus,
        StepperPlus,
        StringInput,
        StatusRowActionBtn,
        CheckPluginBtn,
        ReloadBtn,
        SaveBtn,
        ResetAllBtn,
        ContextCloseItem,
        InfoBackdrop,
        InfoCloseBtn,
        InfoCheckUpdateBtn,
        InfoOpenDirBtn,
        InfoOpenLogBtn,
        InfoHomepageBtn,
    };

    struct HitZone {
        ControlId id = ControlId::None;
        D2D1_RECT_F rect{};
        int index = -1;
        std::wstring tooltip;
        bool tooltipBottom = false;
    };

    struct ToggleItemLayout {
        int settingIndex = -1;
        D2D1_RECT_F rowRect{};
        bool compact = true;
    };

    struct SubGroupLayout {
        float dividerY = 0.0f;
        int parentSettingIndex = -1;
        D2D1_RECT_F headerRect{};
        std::vector<ToggleItemLayout> pills;
    };

    struct StringItemLayout {
        int settingIndex = -1;
        D2D1_RECT_F labelRect{};
        D2D1_RECT_F inputRect{};
    };

    struct SelectItemLayout {
        int settingIndex = -1;
        bool isDropdown = false;
        D2D1_RECT_F labelRect{};
        D2D1_RECT_F controlRect{};
        std::vector<D2D1_RECT_F> segmentRects;
    };

    struct SliderItemLayout {
        int settingIndex = -1;
        D2D1_RECT_F labelRect{};
        D2D1_RECT_F resetRect{};
        D2D1_RECT_F valueRect{};
        D2D1_RECT_F trackRect{};
    };

    struct StepperItemLayout {
        int settingIndex = -1;
        D2D1_RECT_F rowRect{};
        D2D1_RECT_F boxRect{};
        D2D1_RECT_F minusRect{};
        D2D1_RECT_F plusRect{};
    };

    struct OpenDropdownLayout {
        int settingIndex = -1;
        D2D1_RECT_F popupRect{};
        std::vector<D2D1_RECT_F> itemRects;
    };

    struct PluginSwitcherLayout {
        bool open = false;
        D2D1_RECT_F popupRect{};
        std::vector<D2D1_RECT_F> itemRects;
    };

    struct StatusRowEntryLayout {
        bool isHostRow = false;
        int statusRowIndex = -1; // Index into state_.status.rows when !isHostRow
        D2D1_RECT_F rowRect{};
        D2D1_RECT_F btnRect{};
        bool hasActionBtn = false;
    };

    struct StatusSectionLayout {
        bool visible = false;
        D2D1_RECT_F tableRect{};
        std::vector<StatusRowEntryLayout> entries;
        bool showProgressStrip = false;
        D2D1_RECT_F progressStripRect{};
        bool showReloadBtn = false;
        D2D1_RECT_F reloadBtnRect{};
    };

    struct InfoModalLayout {
        D2D1_RECT_F boxRect{};
        D2D1_RECT_F closeBtnRect{};
        D2D1_RECT_F checkUpdateBtnRect{};
        D2D1_RECT_F openDirBtnRect{};
        D2D1_RECT_F openLogBtnRect{};
        D2D1_RECT_F homepageBtnRect{};
    };

    void EnsureResources();
    [[nodiscard]] bool HasPluginSwitcher() const;
    [[nodiscard]] bool TabShowsHostUpdate(size_t tabIdx) const;
    [[nodiscard]] bool TabHasActiveProgress(size_t tabIdx) const;
    [[nodiscard]] bool HasMasterToggle() const;
    [[nodiscard]] std::wstring ResolveHeaderTitle() const;
    [[nodiscard]] float CurrentScrollOffset() const;
    void SetCurrentScrollOffset(float value);
    void ClampScrollOffset();
    void RebuildLayout();
    void SyncSprings(bool snap);

    [[nodiscard]] const HitZone* HitTest(D2D1_POINT_2F pt) const;
    void UpdateHover(D2D1_POINT_2F pt);
    void ShowTooltipForZone(const HitZone* zone);
    void HideTooltip();
    void OpenContextMenu(D2D1_POINT_2F pt);
    void CloseContextMenu();

    void BeginStringEdit(int settingIndex);
    void CommitStringEdit(int settingIndex, bool blurAfter, bool notifyFocusLoss = true);
    void CancelStringEdit(int settingIndex, bool notifyFocusLoss = true);
    void BlurAllStringEdits(bool commit, bool notifyFocusLoss = true);
    [[nodiscard]] int EditingStringIndex() const;
    [[nodiscard]] bool IsSettingDirtyLive(const PluginSettingDef& def) const;
    [[nodiscard]] bool IsTabDirtyLive(uint32_t tabIndex) const;
    [[nodiscard]] bool IsAnyDirtyLive() const;
    bool HandleStringKeyDown(HWND hwnd, WPARAM vk);
    bool HandleStringChar(wchar_t ch);
    void UpdateSliderFromPoint(int settingIndex, float xDip);
    void StepIntegerSetting(int settingIndex, int direction);
    void CloseDropdown();
    void ClosePluginSwitcher();

    void DrawStatusSection(
        ID2D1DeviceContext* dc,
        ID2D1SolidColorBrush* br,
        const D2dUI::AccentPalette& pal,
        const PluginPanelStrings& str,
        std::chrono::steady_clock::time_point now,
        bool& outAnimating) const;

    void DrawInfoModal(
        ID2D1DeviceContext* dc,
        ID2D1SolidColorBrush* br,
        const D2dUI::AccentPalette& pal,
        const PluginPanelStrings& str) const;

    void RequestRender() const;
    void NotifyLayoutChanged() const;

    ID2D1Factory1* d2d_ = nullptr;
    IDWriteFactory* dwrite_ = nullptr;

    PluginPanelState state_{};
    PluginPanelCallbacks callbacks_{};
    std::function<void()> requestRender_;
    std::function<void()> onLayoutChanged_;

    int activeTab_ = 0;
    bool infoOpen_ = false;
    bool pluginSwitcherOpen_ = false;
    int openDropdownSettingIndex_ = -1;
    int draggingSliderSettingIndex_ = -1;
    std::vector<float> scrollOffsets_;
    float contentHeight_ = 0.0f;
    bool layoutDirty_ = true;
    bool pendingDrag_ = false;
    D2D1_POINT_2F dragDownPt_{};

    ControlId hoverId_ = ControlId::None;
    int hoverIndex_ = -1;
    ControlId pressedId_ = ControlId::None;
    int pressedIndex_ = -1;

    D2D1_RECT_F cardRect_{};
    D2D1_RECT_F headerTitleRect_{};
    D2D1_RECT_F hotkeyBadgeRect_{};
    D2D1_RECT_F dirtyPillRect_{};
    D2D1_RECT_F masterLabelRect_{};
    D2D1_RECT_F masterToggleRect_{};
    D2D1_RECT_F infoBtnRect_{};
    D2D1_RECT_F closeBtnRect_{};
    D2D1_RECT_F segTrackRect_{};
    std::vector<D2D1_RECT_F> tabRects_;
    D2D1_RECT_F bodyViewportRect_{};
    D2D1_RECT_F saveBtnRect_{};
    D2D1_RECT_F resetAllBtnRect_{};

    std::vector<ToggleItemLayout> toggleLayouts_;
    std::vector<SubGroupLayout> subGroupLayouts_;
    std::vector<SelectItemLayout> selectLayouts_;
    std::vector<SliderItemLayout> sliderLayouts_;
    std::vector<StepperItemLayout> stepperLayouts_;
    std::vector<StringItemLayout> stringLayouts_;
    OpenDropdownLayout dropdownLayout_{};
    PluginSwitcherLayout switcherLayout_{};
    StatusSectionLayout statusLayout_{};
    InfoModalLayout infoLayout_{};
    std::vector<HitZone> hitZones_;

    D2dUI::Spring masterSpring_{};
    std::unordered_map<std::string, D2dUI::Spring> toggleSprings_;
    std::unordered_map<std::string, D2dUI::TextEditState> stringEdits_;

    D2dUI::TooltipOverlay tooltip_{};
    D2dUI::ToastOverlay toast_{};
    D2dUI::ContextMenuOverlay contextMenu_{};
    D2dUI::BrushCache brushCache_{};
    std::chrono::steady_clock::time_point lastTickTime_{};
    bool tickInitialized_ = false;

    HCURSOR cursorArrow_ = nullptr;
    HCURSOR cursorIBeam_ = nullptr;

    ComPtr<IDWriteTextFormat> fmtTitle17Semi_;
    ComPtr<IDWriteTextFormat> fmtBadge11Semi_;
    ComPtr<IDWriteTextFormat> fmtDirty10Semi_;
    ComPtr<IDWriteTextFormat> fmtEnable11_5_;
    ComPtr<IDWriteTextFormat> fmtTab12Semi_;
    ComPtr<IDWriteTextFormat> fmtRowTitle12_5_;
    ComPtr<IDWriteTextFormat> fmtSubGroup12Semi_;
    ComPtr<IDWriteTextFormat> fmtTagPill12_;
    ComPtr<IDWriteTextFormat> fmtMicroBadge10Semi_;
    ComPtr<IDWriteTextFormat> fmtTableTitle12Semi_;
    ComPtr<IDWriteTextFormat> fmtTableMono11_5_;
    ComPtr<IDWriteTextFormat> fmtCardBody11_5_;
    ComPtr<IDWriteTextFormat> fmtCardStats11_;
    ComPtr<IDWriteTextFormat> fmtInput11_5_;
    ComPtr<IDWriteTextFormat> fmtButton11_5Semi_;
    ComPtr<IDWriteTextFormat> fmtButton12Semi_;
    ComPtr<IDWriteTextFormat> fmtStepperVal12_;
    ComPtr<IDWriteTextFormat> fmtStepperBtn13Bold_;
    ComPtr<IDWriteTextFormat> fmtSliderVal11_5Right_;
    ComPtr<IDWriteTextFormat> fmtAction13Semi_;
    ComPtr<IDWriteTextFormat> fmtAction13_;
    ComPtr<IDWriteTextFormat> fmtToast12Semi_;
    ComPtr<IDWriteTextFormat> fmtTooltip11_;
    ComPtr<IDWriteTextFormat> fmtMenu12_5_;
    ComPtr<IDWriteTextFormat> fmtModalTitle14Semi_;
    ComPtr<IDWriteTextFormat> fmtModalBody11_5Wrap_;
    ComPtr<IDWriteTextFormat> fmtModalVal11_5Right_;

    ComPtr<ID2D1PathGeometry> geoClose_;
    ComPtr<ID2D1StrokeStyle> roundStroke_;
};

} // namespace PluginPanelUI
