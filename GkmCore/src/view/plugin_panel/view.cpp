/**
 * @file view.cpp
 * @brief Direct2D renderer and interaction controller for the generic Dark HUD Plugin panel (Ctrl+F11).
 *
 * Key Mechanisms:
 * - Generic Dark HUD (Proposal 3): Matches FooterView's 425px dark frosted glass shell with
 *   declarative tabs, 5 ABI setting control types, declarative per-tab status/action tables,
 *   and an automatic header plugin switcher when 2+ plugins are loaded.
 * - Data-Driven In-Panel Info Modal: Header 'i' button opens a centered plugin info overlay
 *   populated from local plugin.json with folder/log/update/homepage actions.
 */

#include "view/plugin_panel/view.hpp"

#include "view/common/svg_path.hpp"
#include "view/common/widgets.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <unordered_set>

namespace PluginPanelUI {
namespace {

constexpr float kCardWidth = 425.0f;
constexpr float kCardLeft = 17.5f;
constexpr float kCardTop = 26.0f;
constexpr float kCardHeight = 416.0f;
constexpr float kPadX = 18.0f;
constexpr float kScrollWheelStep = 36.0f;
constexpr float kCompactRowH = 30.0f;
constexpr float kCompactRowGap = 2.0f;
constexpr float kColGap = 10.0f;
constexpr float kPillH = 26.0f;
constexpr float kPillGapX = 6.0f;
constexpr float kPillGapY = 6.0f;
constexpr float kStatusRowH = 30.0f;
constexpr float kStringBlockGap = 8.0f;
constexpr size_t kMaxStringLen = 2048;

constexpr char kCloseIconD[] = "M 0,0 L 12,12 M 12,0 L 0,12";
constexpr char kMasterSettingId[] = "enabled";

std::pair<D2dUI::StatusTone, std::wstring> ResolvePluginRowStatus(
    const PluginStatus& status,
    const PluginPanelStrings& str)
{
    if (status.pluginDownloading) return {D2dUI::StatusTone::Neutral, str.badgeDownloading};
    if (status.pluginChecking) return {D2dUI::StatusTone::Neutral, str.badgeChecking};
    if (status.pluginUpdatePending) {
        std::wstring text = str.badgeRestartPending;
        if (!status.stagedPluginVersion.empty()) {
            text += L" " + status.stagedPluginVersion;
        }
        return {D2dUI::StatusTone::Warning, text};
    }
    if (status.pluginRemoteDeprecated) return {D2dUI::StatusTone::Error, str.badgeDeprecated};
    if (status.pluginRemoteDisabled) return {D2dUI::StatusTone::Warning, str.badgeDisabled};
    if (status.pluginAbiIncompatible) return {D2dUI::StatusTone::Warning, str.badgeAbiRequired};
    if (!status.pluginUpdateConfigured) return {D2dUI::StatusTone::Muted, str.pluginUnconfiguredHint};
    return {D2dUI::StatusTone::Success, str.badgeReady};
}

D2dUI::StatusTone ResolveDeclaredRowTone(const PluginStatusRowItem& row, int32_t pluginState, Locale locale) {
    if (row.showProgress || row.actionBusy) return D2dUI::StatusTone::Neutral;
    if (pluginState == GKM_PLUGIN_STATE_ERROR) return D2dUI::StatusTone::Error;
    const std::wstring& val = row.Value(locale);
    if (val.empty() || val == L"未安装" || val == L"Not Installed") return D2dUI::StatusTone::Muted;
    if (val.find(L'\u2192') != std::wstring::npos) return D2dUI::StatusTone::Warning;
    return D2dUI::StatusTone::Success;
}

std::wstring FormatFloatValue(float val, float step) {
    wchar_t buf[32]{};
    if (step >= 1.0f) {
        std::swprintf(buf, 32, L"%.0f", val);
    } else if (step >= 0.1f) {
        std::swprintf(buf, 32, L"%.1f", val);
    } else {
        std::swprintf(buf, 32, L"%.2f", val);
    }
    return buf;
}

int FindSelectedOptionIndex(const PluginSettingDef& def, int32_t value) {
    for (size_t i = 0; i < def.options.size(); ++i) {
        if (def.options[i].value == value) return static_cast<int>(i);
    }
    return def.options.empty() ? -1 : 0;
}

} // namespace

PluginPanelView::PluginPanelView(ID2D1Factory1* d2d, IDWriteFactory* dwrite)
    : d2d_(d2d), dwrite_(dwrite)
{
    cursorArrow_ = LoadCursorW(nullptr, IDC_ARROW);
    cursorIBeam_ = LoadCursorW(nullptr, IDC_IBEAM);

    masterSpring_.stiffness = 420.0;
    masterSpring_.damping = 28.0;
    masterSpring_.SnapTo(0.0);

    EnsureResources();
    lastTickTime_ = std::chrono::steady_clock::now();
    RebuildLayout();
}

void PluginPanelView::EnsureResources() {
    if (!d2d_ || !dwrite_) return;
    if (!fmtTitle17Semi_) {
        const wchar_t* uiFont = L"Microsoft YaHei UI";
        const wchar_t* segoe = L"Segoe UI";
        const wchar_t* monoFont = L"Consolas";
        fmtTitle17Semi_ = D2dUI::MakeFont(dwrite_, uiFont, 17.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        fmtBadge11Semi_ = D2dUI::MakeFont(dwrite_, segoe, 11.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtDirty10Semi_ = D2dUI::MakeFont(dwrite_, uiFont, 10.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtEnable11_5_ = D2dUI::MakeFont(dwrite_, uiFont, 11.5f, DWRITE_FONT_WEIGHT_NORMAL);
        fmtTab12Semi_ = D2dUI::MakeFont(dwrite_, uiFont, 12.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtRowTitle12_5_ = D2dUI::MakeFont(dwrite_, uiFont, 12.5f, DWRITE_FONT_WEIGHT_NORMAL);
        fmtSubGroup12Semi_ = D2dUI::MakeFont(dwrite_, uiFont, 12.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        fmtTagPill12_ = D2dUI::MakeFont(dwrite_, uiFont, 12.0f, DWRITE_FONT_WEIGHT_MEDIUM);
        fmtMicroBadge10Semi_ = D2dUI::MakeFont(dwrite_, uiFont, 9.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtTableTitle12Semi_ = D2dUI::MakeFont(dwrite_, uiFont, 12.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        fmtTableMono11_5_ = D2dUI::MakeFont(dwrite_, monoFont, 11.5f, DWRITE_FONT_WEIGHT_NORMAL);
        fmtCardBody11_5_ = D2dUI::MakeFont(dwrite_, uiFont, 11.5f, DWRITE_FONT_WEIGHT_NORMAL);
        fmtCardStats11_ = D2dUI::MakeFont(dwrite_, uiFont, 11.0f, DWRITE_FONT_WEIGHT_NORMAL);
        auto setEllipsis = [&](IDWriteTextFormat* fmt) {
            if (!fmt) return;
            DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            Microsoft::WRL::ComPtr<IDWriteInlineObject> sign;
            if (SUCCEEDED(dwrite_->CreateEllipsisTrimmingSign(fmt, &sign))) {
                fmt->SetTrimming(&trim, sign.Get());
            } else {
                fmt->SetTrimming(&trim, nullptr);
            }
        };
        setEllipsis(fmtTableMono11_5_.Get());
        setEllipsis(fmtCardStats11_.Get());
        fmtInput11_5_ = D2dUI::MakeFont(dwrite_, monoFont, 11.5f, DWRITE_FONT_WEIGHT_NORMAL);
        fmtButton11_5Semi_ = D2dUI::MakeFont(dwrite_, uiFont, 11.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtButton12Semi_ = D2dUI::MakeFont(dwrite_, uiFont, 12.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtStepperVal12_ = D2dUI::MakeFont(dwrite_, monoFont, 12.0f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtStepperBtn13Bold_ = D2dUI::MakeFont(dwrite_, segoe, 13.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtSliderVal11_5Right_ = D2dUI::MakeFont(dwrite_, monoFont, 11.5f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_TRAILING);
        fmtAction13Semi_ = D2dUI::MakeFont(dwrite_, uiFont, 13.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtAction13_ = D2dUI::MakeFont(dwrite_, uiFont, 13.0f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtToast12Semi_ = D2dUI::MakeFont(dwrite_, uiFont, 12.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtTooltip11_ = D2dUI::MakeFont(dwrite_, uiFont, 11.0f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER);
        fmtMenu12_5_ = D2dUI::MakeFont(dwrite_, uiFont, 12.5f, DWRITE_FONT_WEIGHT_NORMAL);
        fmtModalTitle14Semi_ = D2dUI::MakeFont(dwrite_, uiFont, 14.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        fmtModalBody11_5Wrap_ = D2dUI::MakeFont(
            dwrite_, uiFont, 11.5f, DWRITE_FONT_WEIGHT_NORMAL,
            DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        if (fmtModalBody11_5Wrap_) {
            fmtModalBody11_5Wrap_->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        }
        fmtModalVal11_5Right_ = D2dUI::MakeFont(
            dwrite_, monoFont, 11.5f, DWRITE_FONT_WEIGHT_NORMAL,
            DWRITE_TEXT_ALIGNMENT_TRAILING);
    }

    if (!geoClose_) {
        geoClose_ = D2dUI::CreateGeometryFromSvgPath(d2d_, kCloseIconD);
        roundStroke_ = D2dUI::MakeRoundStrokeStyle(d2d_);
    }
}

bool PluginPanelView::HasPluginSwitcher() const {
    return state_.plugins.size() > 1u;
}

bool PluginPanelView::TabShowsHostUpdate(size_t tabIdx) const {
    if (tabIdx >= state_.tabs.size()) return false;
    return state_.tabs[tabIdx].showHostUpdate;
}

bool PluginPanelView::TabHasActiveProgress(size_t tabIdx) const {
    if (TabShowsHostUpdate(tabIdx) && state_.status.pluginDownloading) {
        return true;
    }
    for (const auto& row : state_.status.rows) {
        if (static_cast<size_t>(row.tabIndex) == tabIdx && row.showProgress) {
            return true;
        }
    }
    return false;
}

bool PluginPanelView::HasMasterToggle() const {
    const PluginSettingDef* def = FindSetting(state_, kMasterSettingId);
    return def && def->type == GKM_PLUGIN_SETTING_BOOLEAN;
}

std::wstring PluginPanelView::ResolveHeaderTitle() const {
    const std::wstring& fromAbout = state_.about.Name(state_.locale);
    if (!fromAbout.empty()) return fromAbout;
    return GetStrings(state_.locale).headerTitle;
}

float PluginPanelView::CurrentScrollOffset() const {
    if (activeTab_ < 0 || activeTab_ >= static_cast<int>(scrollOffsets_.size())) {
        return 0.0f;
    }
    return scrollOffsets_[activeTab_];
}

void PluginPanelView::SetCurrentScrollOffset(float value) {
    if (activeTab_ < 0 || activeTab_ >= static_cast<int>(scrollOffsets_.size())) return;
    const float viewH = std::max(0.0f, bodyViewportRect_.bottom - bodyViewportRect_.top);
    const float maxScroll = std::max(0.0f, contentHeight_ - viewH);
    scrollOffsets_[activeTab_] = std::clamp(value, 0.0f, maxScroll);
}

void PluginPanelView::ClampScrollOffset() {
    SetCurrentScrollOffset(CurrentScrollOffset());
}

void PluginPanelView::SyncSprings(bool snap) {
    const bool masterVal = HasMasterToggle() && GetBoolValue(state_, kMasterSettingId, true);
    if (snap) {
        masterSpring_.SnapTo(masterVal ? 1.0 : 0.0);
    } else {
        masterSpring_.AnimateTo(masterVal ? 1.0 : 0.0);
    }

    for (const auto& def : state_.settings) {
        if (def.type != GKM_PLUGIN_SETTING_BOOLEAN) continue;
        const bool val = GetBoolValue(state_, def.id, def.defaultBool);
        auto [it, inserted] = toggleSprings_.try_emplace(def.id);
        it->second.stiffness = 420.0;
        it->second.damping = 28.0;
        if (snap || inserted) {
            it->second.SnapTo(val ? 1.0 : 0.0);
        } else {
            it->second.AnimateTo(val ? 1.0 : 0.0);
        }
    }
}

void PluginPanelView::SetState(const PluginPanelState& state) {
    const bool firstLoad = state_.settings.empty() && state_.tabs.empty();
    const bool pluginChanged = !state_.pluginId.empty() && state_.pluginId != state.pluginId;
    const bool prevTabCountDiffers = state_.tabs.size() != state.tabs.size();

    BlurAllStringEdits(false, true);
    state_ = state;

    if (pluginChanged) {
        activeTab_ = 0;
        infoOpen_ = false;
        pluginSwitcherOpen_ = false;
        openDropdownSettingIndex_ = -1;
        draggingSliderSettingIndex_ = -1;
        toggleSprings_.clear();
        stringEdits_.clear();
        scrollOffsets_.assign(state_.tabs.size(), 0.0f);
    } else if (prevTabCountDiffers) {
        scrollOffsets_.assign(state_.tabs.size(), 0.0f);
    }
    if (state_.tabs.empty()) {
        activeTab_ = 0;
    } else {
        activeTab_ = std::clamp(activeTab_, 0, static_cast<int>(state_.tabs.size()) - 1);
    }

    for (const auto& def : state_.settings) {
        if (def.type != GKM_PLUGIN_SETTING_STRING) continue;
        auto& edit = stringEdits_[def.id];
        if (!edit.focused) {
            edit.text = GetStringValue(state_, def.id);
        }
    }

    SyncSprings(firstLoad || pluginChanged);
    layoutDirty_ = true;
    RebuildLayout();
    NotifyLayoutChanged();
    RequestRender();
}

void PluginPanelView::SetStatus(const PluginStatus& status) {
    if (state_.status == status) return;
    const size_t tabIdx = static_cast<size_t>(std::max(0, activeTab_));
    const bool prevProg = TabHasActiveProgress(tabIdx);
    const auto& prevRows = state_.status.rows;
    const auto& nextRows = status.rows;
    bool layoutChanged = (prevRows.size() != nextRows.size());
    if (!layoutChanged) {
        for (size_t i = 0; i < prevRows.size(); ++i) {
            if (prevRows[i].tabIndex != nextRows[i].tabIndex ||
                prevRows[i].ActionLabel(state_.locale) != nextRows[i].ActionLabel(state_.locale) ||
                prevRows[i].showProgress != nextRows[i].showProgress) {
                layoutChanged = true;
                break;
            }
        }
    }
    state_.status = status;
    const bool nextProg = TabHasActiveProgress(tabIdx);
    if (layoutChanged || prevProg != nextProg) {
        RebuildLayout();
        NotifyLayoutChanged();
    }
    RequestRender();
}

void PluginPanelView::SetTheme(AccentTheme theme) {
    if (state_.theme == theme) return;
    state_.theme = theme;
    RequestRender();
}

void PluginPanelView::SetLocale(Locale locale) {
    if (state_.locale == locale) return;
    state_.locale = locale;
    layoutDirty_ = true;
    RebuildLayout();
    NotifyLayoutChanged();
    RequestRender();
}

void PluginPanelView::TriggerToast(const std::wstring& message) {
    toast_.Trigger(message);
    RequestRender();
}

void PluginPanelView::RebuildLayout() {
    EnsureResources();
    layoutDirty_ = false;
    hitZones_.clear();
    toggleLayouts_.clear();
    subGroupLayouts_.clear();
    selectLayouts_.clear();
    sliderLayouts_.clear();
    stepperLayouts_.clear();
    stringLayouts_.clear();
    dropdownLayout_ = {};
    switcherLayout_ = {};
    statusLayout_ = {};
    infoLayout_ = {};

    const auto& str = GetStrings(state_.locale);
    const std::wstring headerTitle = ResolveHeaderTitle();
    const float innerL = kCardLeft + kPadX;
    const float innerR = kCardLeft + kCardWidth - kPadX;
    float y = kCardTop + 14.0f;

    // 1. Header bar (34px)
    const float headerMidY = y + 17.0f;
    const float titleW = D2dUI::MeasureWidth(dwrite_, fmtTitle17Semi_.Get(), headerTitle);
    if (HasPluginSwitcher()) {
        headerTitleRect_ = D2D1::RectF(innerL - 6.0f, y + 2.0f, innerL + titleW + 22.0f, y + 32.0f);
    } else {
        headerTitleRect_ = D2D1::RectF(innerL, y, innerL + titleW, y + 34.0f);
    }

    const float badgeW = D2dUI::MeasureWidth(dwrite_, fmtBadge11Semi_.Get(), str.headerSubtitle) + 12.0f;
    hotkeyBadgeRect_ = D2D1::RectF(
        headerTitleRect_.right + 6.0f,
        headerMidY - 9.0f,
        headerTitleRect_.right + 6.0f + badgeW,
        headerMidY + 9.0f);

    const float dirtyW = D2dUI::MeasureWidth(dwrite_, fmtDirty10Semi_.Get(), str.dirtyBadge) + 10.0f;
    dirtyPillRect_ = D2D1::RectF(
        hotkeyBadgeRect_.right + 6.0f,
        headerMidY - 8.0f,
        hotkeyBadgeRect_.right + 6.0f + dirtyW,
        headerMidY + 8.0f);

    closeBtnRect_ = D2D1::RectF(innerR - 26.0f, headerMidY - 13.0f, innerR, headerMidY + 13.0f);
    infoBtnRect_ = D2D1::RectF(closeBtnRect_.left - 4.0f - 26.0f, headerMidY - 13.0f, closeBtnRect_.left - 4.0f, headerMidY + 13.0f);

    if (HasMasterToggle()) {
        masterToggleRect_ = D2D1::RectF(
            infoBtnRect_.left - 8.0f - 40.0f,
            headerMidY - 10.0f,
            infoBtnRect_.left - 8.0f,
            headerMidY + 10.0f);
        const float masterLabelW = D2dUI::MeasureWidth(dwrite_, fmtEnable11_5_.Get(), str.masterEnabled);
        masterLabelRect_ = D2D1::RectF(
            masterToggleRect_.left - 6.0f - masterLabelW,
            y,
            masterToggleRect_.left - 6.0f,
            y + 34.0f);
    } else {
        masterToggleRect_ = {};
        masterLabelRect_ = {};
    }

    y += 34.0f + 10.0f;

    // 2. Segmented Tab Bar (32px, collapsed when plugin defines <= 1 tab)
    if (state_.tabs.size() > 1u) {
        segTrackRect_ = D2D1::RectF(innerL, y, innerR, y + 32.0f);
        D2dUI::ComputeSegmentedTabRects(segTrackRect_, state_.tabs.size(), tabRects_);
        y += 32.0f + 10.0f;
    } else {
        segTrackRect_ = {};
        tabRects_.clear();
    }

    // 3. Body Viewport
    const float footerTop = kCardTop + kCardHeight - 16.0f - 34.0f;
    bodyViewportRect_ = D2D1::RectF(kCardLeft + 1.0f, y, kCardLeft + kCardWidth - 1.0f, footerTop - 10.0f);

    const size_t activeTabIdx = static_cast<size_t>(std::max(0, activeTab_));
    const bool showMaster = HasMasterToggle();
    const float contentL = innerL;
    const float contentR = innerR;
    const float contentW = contentR - contentL;

    float localY = 2.0f;
    const auto computeScrollRect = [&](float left, float top, float right, float bottom) {
        const float scrollY = CurrentScrollOffset();
        return D2D1::RectF(left, bodyViewportRect_.top + top - scrollY, right, bodyViewportRect_.top + bottom - scrollY);
    };

    // Declarative status / action rows for the active tab (+ optional host plugin update row)
    {
        const bool showHostRow = TabShowsHostUpdate(activeTabIdx);
        std::vector<int> tabRowIndices;
        for (int i = 0; i < static_cast<int>(state_.status.rows.size()); ++i) {
            if (static_cast<size_t>(state_.status.rows[i].tabIndex) == activeTabIdx) {
                tabRowIndices.push_back(i);
            }
        }

        if (showHostRow || !tabRowIndices.empty()) {
            statusLayout_.visible = true;
            const float tableL = kCardLeft + 1.0f;
            const float tableR = kCardLeft + kCardWidth - 1.0f;
            const float tableTop = localY;

            auto appendEntry = [&](bool isHost, int rowIdx, const std::wstring& btnLabel) {
                StatusRowEntryLayout e{};
                e.isHostRow = isHost;
                e.statusRowIndex = rowIdx;
                e.rowRect = D2D1::RectF(tableL, localY, tableR, localY + kStatusRowH);
                e.hasActionBtn = !btnLabel.empty();
                if (e.hasActionBtn) {
                    const float bw = std::max(46.0f, D2dUI::MeasureWidth(dwrite_, fmtButton11_5Semi_.Get(), btnLabel) + 16.0f);
                    e.btnRect = D2D1::RectF(tableR - 14.0f - bw, localY + 4.0f, tableR - 14.0f, localY + kStatusRowH - 4.0f);
                }
                localY += kStatusRowH;
                statusLayout_.entries.push_back(e);
            };

            if (showHostRow) {
                appendEntry(true, -1, str.shortCheckBtn);
            }
            for (int rIdx : tabRowIndices) {
                appendEntry(false, rIdx, state_.status.rows[rIdx].ActionLabel(state_.locale));
            }

            statusLayout_.showProgressStrip = TabHasActiveProgress(activeTabIdx);
            if (statusLayout_.showProgressStrip) {
                statusLayout_.progressStripRect = D2D1::RectF(tableL, localY, tableR, localY + 30.0f);
                localY += 30.0f;
            }
            statusLayout_.tableRect = D2D1::RectF(tableL, tableTop, tableR, localY);
            localY += 10.0f;

            if (state_.supportsReload) {
                statusLayout_.showReloadBtn = true;
                statusLayout_.reloadBtnRect = D2D1::RectF(contentL, localY, contentR, localY + 28.0f);
                localY += 28.0f + 10.0f;
            }
        }
    }

    // Identify boolean sub-groups on the active tab: any boolean setting that has child booleans
    // depending on it renders below a divider with calm wrapping status-dot tag pills.
    std::unordered_set<std::string> groupParentIds;
    std::unordered_set<int> consumedBoolIndices;
    for (int i = 0; i < static_cast<int>(state_.settings.size()); ++i) {
        const auto& def = state_.settings[i];
        if (static_cast<int>(def.tabIndex) != activeTab_ || def.type != GKM_PLUGIN_SETTING_BOOLEAN) continue;
        if (def.dependsOn.empty() || def.dependsOn == kMasterSettingId) continue;
        const PluginSettingDef* parent = FindSetting(state_, def.dependsOn);
        if (parent && parent->type == GKM_PLUGIN_SETTING_BOOLEAN && static_cast<int>(parent->tabIndex) == activeTab_) {
            groupParentIds.insert(parent->id);
        }
    }

    // Top-level boolean toggles on this tab arranged in a compact 2-column grid.
    std::vector<int> primaryBoolIndices;
    for (int i = 0; i < static_cast<int>(state_.settings.size()); ++i) {
        const auto& def = state_.settings[i];
        if (static_cast<int>(def.tabIndex) != activeTab_ || def.type != GKM_PLUGIN_SETTING_BOOLEAN) continue;
        if (showMaster && def.id == kMasterSettingId) continue;
        if (groupParentIds.contains(def.id)) continue;
        if (!def.dependsOn.empty() && groupParentIds.contains(def.dependsOn)) continue;
        primaryBoolIndices.push_back(i);
        consumedBoolIndices.insert(i);
    }

    if (!primaryBoolIndices.empty()) {
        const float colW = (contentW - kColGap) * 0.5f;
        for (size_t idx = 0; idx < primaryBoolIndices.size(); ++idx) {
            const int col = static_cast<int>(idx % 2);
            const int row = static_cast<int>(idx / 2);
            const float x0 = contentL + col * (colW + kColGap);
            const float y0 = localY + row * (kCompactRowH + kCompactRowGap);
            toggleLayouts_.push_back({primaryBoolIndices[idx], D2D1::RectF(x0, y0, x0 + colW, y0 + kCompactRowH), true});
        }
        const size_t numRows = (primaryBoolIndices.size() + 1) / 2;
        localY += static_cast<float>(numRows) * (kCompactRowH + kCompactRowGap) - kCompactRowGap + 10.0f;
    }

    // Sub-groups: divider + group header toggle + calm wrapping status-dot tag pills.
    for (int i = 0; i < static_cast<int>(state_.settings.size()); ++i) {
        const auto& parentDef = state_.settings[i];
        if (static_cast<int>(parentDef.tabIndex) != activeTab_ || parentDef.type != GKM_PLUGIN_SETTING_BOOLEAN) continue;
        if (!groupParentIds.contains(parentDef.id)) continue;

        SubGroupLayout grp{};
        grp.dividerY = localY;
        localY += 10.0f;
        grp.parentSettingIndex = i;
        grp.headerRect = D2D1::RectF(contentL, localY, contentR, localY + 26.0f);
        localY += 26.0f + 8.0f;

        float px = contentL;
        float py = localY;
        for (int c = 0; c < static_cast<int>(state_.settings.size()); ++c) {
            const auto& child = state_.settings[c];
            if (static_cast<int>(child.tabIndex) != activeTab_ || child.type != GKM_PLUGIN_SETTING_BOOLEAN) continue;
            if (child.dependsOn != parentDef.id) continue;

            const float pillW = D2dUI::MeasureStatusTagPillWidth(dwrite_, fmtTagPill12_.Get(), child.Title(state_.locale));
            if (px > contentL && px + pillW > contentR + 0.5f) {
                px = contentL;
                py += kPillH + kPillGapY;
            }
            grp.pills.push_back({c, D2D1::RectF(px, py, px + pillW, py + kPillH), true});
            px += pillW + kPillGapX;
        }
        localY = py + (grp.pills.empty() ? 0.0f : kPillH + 10.0f);
        subGroupLayouts_.push_back(std::move(grp));
    }

    // SELECT controls on the active tab (<=3 options: 1-of-N segmented bar; >=4: dropdown).
    for (int i = 0; i < static_cast<int>(state_.settings.size()); ++i) {
        const auto& def = state_.settings[i];
        if (static_cast<int>(def.tabIndex) != activeTab_ || def.type != GKM_PLUGIN_SETTING_SELECT) continue;
        if (def.options.empty()) continue;

        SelectItemLayout item{};
        item.settingIndex = i;
        item.isDropdown = (def.options.size() >= 4u);
        item.labelRect = D2D1::RectF(contentL + 1.0f, localY, contentR, localY + 17.0f);
        localY += 19.0f;
        const float ctrlH = item.isDropdown ? 28.0f : 30.0f;
        item.controlRect = D2D1::RectF(contentL, localY, contentR, localY + ctrlH);
        if (!item.isDropdown) {
            D2dUI::ComputeSegmentedTabRects(item.controlRect, def.options.size(), item.segmentRects);
        }
        localY += ctrlH + 9.0f;
        selectLayouts_.push_back(std::move(item));
    }

    // DECIMAL controls on the active tab (modern slider + reset badge + right value readout).
    for (int i = 0; i < static_cast<int>(state_.settings.size()); ++i) {
        const auto& def = state_.settings[i];
        if (static_cast<int>(def.tabIndex) != activeTab_ || def.type != GKM_PLUGIN_SETTING_DECIMAL) continue;

        SliderItemLayout item{};
        item.settingIndex = i;
        const float sliderTitleW = D2dUI::MeasureWidth(dwrite_, fmtRowTitle12_5_.Get(), def.Title(state_.locale));
        item.labelRect = D2D1::RectF(contentL + 1.0f, localY, contentL + 1.0f + sliderTitleW + 4.0f, localY + 18.0f);
        const float resetW = D2dUI::MeasureWidth(dwrite_, fmtMicroBadge10Semi_.Get(), str.resetItemBadge) + 12.0f;
        item.resetRect = D2D1::RectF(item.labelRect.right + 4.0f, localY + 1.5f, item.labelRect.right + 4.0f + resetW, localY + 16.5f);
        item.valueRect = D2D1::RectF(contentR - 72.0f, localY, contentR, localY + 18.0f);
        localY += 20.0f;
        item.trackRect = D2D1::RectF(contentL, localY, contentR, localY + 24.0f);
        localY += 24.0f + 8.0f;
        sliderLayouts_.push_back(item);
    }

    // INTEGER controls on the active tab (compact row with - | value | + stepper).
    for (int i = 0; i < static_cast<int>(state_.settings.size()); ++i) {
        const auto& def = state_.settings[i];
        if (static_cast<int>(def.tabIndex) != activeTab_ || def.type != GKM_PLUGIN_SETTING_INTEGER) continue;

        StepperItemLayout item{};
        item.settingIndex = i;
        item.rowRect = D2D1::RectF(contentL, localY, contentR, localY + 30.0f);
        constexpr float kBoxW = 120.0f;
        constexpr float kBtnW = 28.0f;
        item.boxRect = D2D1::RectF(contentR - kBoxW, localY + 2.0f, contentR, localY + 28.0f);
        item.minusRect = D2D1::RectF(item.boxRect.left + 1.0f, item.boxRect.top + 1.0f, item.boxRect.left + kBtnW, item.boxRect.bottom - 1.0f);
        item.plusRect = D2D1::RectF(item.boxRect.right - kBtnW, item.boxRect.top + 1.0f, item.boxRect.right - 1.0f, item.boxRect.bottom - 1.0f);
        localY += 30.0f + 4.0f;
        stepperLayouts_.push_back(item);
    }

    // String inputs on the active tab.
    for (int i = 0; i < static_cast<int>(state_.settings.size()); ++i) {
        const auto& def = state_.settings[i];
        if (static_cast<int>(def.tabIndex) != activeTab_ || def.type != GKM_PLUGIN_SETTING_STRING) continue;

        const D2D1_RECT_F labelR = D2D1::RectF(contentL + 1.0f, localY, contentR, localY + 17.0f);
        localY += 19.0f;
        const D2D1_RECT_F inputR = D2D1::RectF(contentL, localY, contentR, localY + 28.0f);
        localY += 28.0f + kStringBlockGap;
        stringLayouts_.push_back({i, labelR, inputR});
    }

    contentHeight_ = localY + 2.0f;
    ClampScrollOffset();

    // 4. Footer action row & card rect
    constexpr float btnsTotalW = 138.0f + 12.0f + 138.0f;
    const float btnsLeft = kCardLeft + (kCardWidth - btnsTotalW) * 0.5f;
    saveBtnRect_ = D2D1::RectF(btnsLeft, footerTop, btnsLeft + 138.0f, footerTop + 34.0f);
    resetAllBtnRect_ = D2D1::RectF(btnsLeft + 150.0f, footerTop, btnsLeft + 288.0f, footerTop + 34.0f);
    cardRect_ = D2D1::RectF(kCardLeft, kCardTop, kCardLeft + kCardWidth, kCardTop + kCardHeight);

    // 5. Info modal layout (centered inside cardRect_)
    constexpr float modalW = 344.0f;
    constexpr float modalH = 286.0f;
    const float modalL = kCardLeft + (kCardWidth - modalW) * 0.5f;
    const float modalT = kCardTop + (kCardHeight - modalH) * 0.5f;
    infoLayout_.boxRect = D2D1::RectF(modalL, modalT, modalL + modalW, modalT + modalH);
    infoLayout_.closeBtnRect = D2D1::RectF(modalL + modalW - 36.0f, modalT + 9.0f, modalL + modalW - 12.0f, modalT + 33.0f);
    const float updBtnW = std::max(58.0f, D2dUI::MeasureWidth(dwrite_, fmtButton11_5Semi_.Get(), str.aboutCheckUpdateBtn) + 14.0f);
    infoLayout_.checkUpdateBtnRect = D2D1::RectF(
        infoLayout_.closeBtnRect.left - 6.0f - updBtnW,
        modalT + 10.0f,
        infoLayout_.closeBtnRect.left - 6.0f,
        modalT + 32.0f);
    const float mBtnY = modalT + modalH - 14.0f - 28.0f;
    const float mInnerW = modalW - 32.0f;
    const float mBtnGap = 8.0f;
    const float mBtnW = (mInnerW - mBtnGap * 2.0f) / 3.0f;
    infoLayout_.openDirBtnRect = D2D1::RectF(modalL + 16.0f, mBtnY, modalL + 16.0f + mBtnW, mBtnY + 28.0f);
    infoLayout_.openLogBtnRect = D2D1::RectF(infoLayout_.openDirBtnRect.right + mBtnGap, mBtnY, infoLayout_.openDirBtnRect.right + mBtnGap + mBtnW, mBtnY + 28.0f);
    infoLayout_.homepageBtnRect = D2D1::RectF(infoLayout_.openLogBtnRect.right + mBtnGap, mBtnY, modalL + modalW - 16.0f, mBtnY + 28.0f);

    // 6. Hit zones (modal captures all hits while open)
    if (infoOpen_) {
        hitZones_.push_back({ControlId::InfoCloseBtn, infoLayout_.closeBtnRect, -1, L"", false});
        hitZones_.push_back({ControlId::InfoCheckUpdateBtn, infoLayout_.checkUpdateBtnRect, -1, L"", false});
        hitZones_.push_back({ControlId::InfoOpenDirBtn, infoLayout_.openDirBtnRect, -1, L"", false});
        hitZones_.push_back({ControlId::InfoOpenLogBtn, infoLayout_.openLogBtnRect, -1, L"", false});
        hitZones_.push_back({ControlId::InfoHomepageBtn, infoLayout_.homepageBtnRect, -1, L"", false});
        hitZones_.push_back({ControlId::InfoBackdrop, cardRect_, -1, L"", false});
        return;
    }

    // Plugin switcher popup captures hits above panel controls when open.
    if (pluginSwitcherOpen_ && HasPluginSwitcher()) {
        constexpr float kItemH = 28.0f;
        constexpr float kPad = 4.0f;
        float maxW = std::max(188.0f, headerTitleRect_.right - headerTitleRect_.left);
        for (const auto& p : state_.plugins) {
            maxW = std::max(maxW, D2dUI::MeasureWidth(dwrite_, fmtRowTitle12_5_.Get(), p.Label(state_.locale)) + 42.0f);
        }
        maxW = std::min(maxW, kCardWidth - 36.0f);
        const float popH = kPad * 2.0f + static_cast<float>(state_.plugins.size()) * kItemH;
        const float popLeft = headerTitleRect_.left;
        const float popTop = headerTitleRect_.bottom + 4.0f;
        switcherLayout_.open = true;
        switcherLayout_.popupRect = D2D1::RectF(popLeft, popTop, popLeft + maxW, popTop + popH);
        switcherLayout_.itemRects.clear();
        for (size_t i = 0; i < state_.plugins.size(); ++i) {
            const float y0 = popTop + kPad + static_cast<float>(i) * kItemH;
            const D2D1_RECT_F ir = D2D1::RectF(popLeft + kPad, y0, popLeft + maxW - kPad, y0 + kItemH);
            switcherLayout_.itemRects.push_back(ir);
            hitZones_.push_back({ControlId::PluginSwitcherItem, ir, static_cast<int>(i), L"", false});
        }
        hitZones_.push_back({ControlId::PluginSwitcherTrigger, headerTitleRect_, -1, str.switchPluginTooltip, true});
        hitZones_.push_back({ControlId::PluginSwitcherBackdrop, cardRect_, -1, L"", false});
        return;
    }

    // Open dropdown popup captures hits above body controls.
    if (openDropdownSettingIndex_ >= 0) {
        bool found = false;
        for (const auto& sel : selectLayouts_) {
            if (sel.settingIndex != openDropdownSettingIndex_ || !sel.isDropdown) continue;
            const auto& def = state_.settings[sel.settingIndex];
            const D2D1_RECT_F trigScr = computeScrollRect(sel.controlRect.left, sel.controlRect.top, sel.controlRect.right, sel.controlRect.bottom);
            constexpr float kItemH = 26.0f;
            constexpr float kPad = 4.0f;
            const float popH = kPad * 2.0f + static_cast<float>(def.options.size()) * kItemH;
            float popTop = trigScr.bottom + 4.0f;
            if (popTop + popH > cardRect_.bottom - 8.0f) {
                popTop = std::max(cardRect_.top + 8.0f, trigScr.top - 4.0f - popH);
            }
            dropdownLayout_.settingIndex = sel.settingIndex;
            dropdownLayout_.popupRect = D2D1::RectF(trigScr.left, popTop, trigScr.right, popTop + popH);
            dropdownLayout_.itemRects.clear();
            for (size_t o = 0; o < def.options.size(); ++o) {
                const float y0 = popTop + kPad + static_cast<float>(o) * kItemH;
                const D2D1_RECT_F ir = D2D1::RectF(trigScr.left + kPad, y0, trigScr.right - kPad, y0 + kItemH);
                dropdownLayout_.itemRects.push_back(ir);
                hitZones_.push_back({ControlId::DropdownItem, ir, static_cast<int>(o), L"", false});
            }
            hitZones_.push_back({ControlId::DropdownBackdrop, cardRect_, -1, L"", false});
            found = true;
            break;
        }
        if (found) return;
        openDropdownSettingIndex_ = -1;
    }

    if (contextMenu_.visible) {
        hitZones_.push_back({ControlId::ContextCloseItem, contextMenu_.itemRect, -1, L"", false});
    }
    if (HasPluginSwitcher()) {
        hitZones_.push_back({ControlId::PluginSwitcherTrigger, headerTitleRect_, -1, str.switchPluginTooltip, true});
    }
    if (HasMasterToggle()) {
        const PluginSettingDef* masterDef = FindSetting(state_, kMasterSettingId);
        const std::wstring tip = masterDef ? masterDef->Desc(state_.locale) : L"";
        hitZones_.push_back({ControlId::MasterToggle, masterToggleRect_, -1, tip, true});
    }
    hitZones_.push_back({ControlId::InfoBtn, infoBtnRect_, -1, str.infoTooltip, true});
    hitZones_.push_back({ControlId::CloseBtn, closeBtnRect_, -1, str.closeTooltip, true});

    for (int i = 0; i < static_cast<int>(tabRects_.size()); ++i) {
        hitZones_.push_back({ControlId::TabBtn, tabRects_[i], i, L"", false});
    }

    auto pushClippedHit = [&](ControlId id, D2D1_RECT_F localRect, int index, const std::wstring& tip) {
        const D2D1_RECT_F sr = computeScrollRect(localRect.left, localRect.top, localRect.right, localRect.bottom);
        if (sr.bottom <= bodyViewportRect_.top || sr.top >= bodyViewportRect_.bottom) return;
        const D2D1_RECT_F clipped = D2D1::RectF(
            sr.left,
            std::max(sr.top, bodyViewportRect_.top),
            sr.right,
            std::min(sr.bottom, bodyViewportRect_.bottom));
        if (clipped.bottom > clipped.top) {
            hitZones_.push_back({id, clipped, index, tip, false});
        }
    };

    if (statusLayout_.visible) {
        for (const auto& entry : statusLayout_.entries) {
            if (!entry.hasActionBtn) continue;
            if (entry.isHostRow) {
                pushClippedHit(ControlId::CheckPluginBtn, entry.btnRect, -1, L"");
            } else {
                pushClippedHit(ControlId::StatusRowActionBtn, entry.btnRect, entry.statusRowIndex, L"");
            }
        }
        if (statusLayout_.showReloadBtn) {
            pushClippedHit(ControlId::ReloadBtn, statusLayout_.reloadBtnRect, -1, L"");
        }
    }
    for (const auto& item : toggleLayouts_) {
        const auto& def = state_.settings[item.settingIndex];
        pushClippedHit(ControlId::ToggleRow, item.rowRect, item.settingIndex, def.Desc(state_.locale));
    }
    for (const auto& grp : subGroupLayouts_) {
        const auto& pDef = state_.settings[grp.parentSettingIndex];
        pushClippedHit(ControlId::ToggleRow, grp.headerRect, grp.parentSettingIndex, pDef.Desc(state_.locale));
        for (const auto& pill : grp.pills) {
            const auto& cDef = state_.settings[pill.settingIndex];
            pushClippedHit(ControlId::TagPill, pill.rowRect, pill.settingIndex, cDef.Desc(state_.locale));
        }
    }
    for (const auto& item : selectLayouts_) {
        const auto& def = state_.settings[item.settingIndex];
        if (item.isDropdown) {
            pushClippedHit(ControlId::DropdownTrigger, item.controlRect, item.settingIndex, def.Desc(state_.locale));
        } else {
            for (size_t o = 0; o < item.segmentRects.size(); ++o) {
                const int encoded = (item.settingIndex << 8) | static_cast<int>(o);
                pushClippedHit(ControlId::SelectSegOption, item.segmentRects[o], encoded, def.Desc(state_.locale));
            }
        }
    }
    for (const auto& item : sliderLayouts_) {
        const auto& def = state_.settings[item.settingIndex];
        const float curVal = GetFloatValue(state_, def.id, def.defaultFloat);
        if (std::abs(curVal - def.defaultFloat) > def.step * 0.01f) {
            pushClippedHit(ControlId::SliderResetBadge, item.resetRect, item.settingIndex, L"");
        }
        pushClippedHit(ControlId::SliderTrack, item.trackRect, item.settingIndex, def.Desc(state_.locale));
    }
    for (const auto& item : stepperLayouts_) {
        const auto& def = state_.settings[item.settingIndex];
        pushClippedHit(ControlId::StepperMinus, item.minusRect, item.settingIndex, def.Desc(state_.locale));
        pushClippedHit(ControlId::StepperPlus, item.plusRect, item.settingIndex, def.Desc(state_.locale));
    }
    for (const auto& item : stringLayouts_) {
        const auto& def = state_.settings[item.settingIndex];
        pushClippedHit(ControlId::StringInput, item.inputRect, item.settingIndex, def.Desc(state_.locale));
    }

    hitZones_.push_back({ControlId::SaveBtn, saveBtnRect_, -1, str.saveTooltip, false});
    hitZones_.push_back({ControlId::ResetAllBtn, resetAllBtnRect_, -1, str.resetAllTooltip, false});
    hitZones_.push_back({ControlId::CardDrag, cardRect_, -1, L"", false});
}

void PluginPanelView::DrawStatusSection(
    ID2D1DeviceContext* dc,
    ID2D1SolidColorBrush* br,
    const D2dUI::AccentPalette& pal,
    const PluginPanelStrings& str,
    std::chrono::steady_clock::time_point now,
    bool& outAnimating) const
{
    const float scrollY = CurrentScrollOffset();
    const auto toScreen = [&](D2D1_RECT_F r) {
        return D2D1::RectF(r.left, bodyViewportRect_.top + r.top - scrollY, r.right, bodyViewportRect_.top + r.bottom - scrollY);
    };

    const D2D1_RECT_F tableR = toScreen(statusLayout_.tableRect);
    br->SetColor(D2dUI::RgbaColor(24, 27, 31, 0.48f));
    dc->FillRectangle(tableR, br);
    br->SetColor(D2dUI::RgbaColor(255, 255, 255, 0.085f));
    dc->DrawLine(D2D1::Point2F(tableR.left, tableR.top), D2D1::Point2F(tableR.right, tableR.top), br, 1.0f);
    dc->DrawLine(D2D1::Point2F(tableR.left, tableR.bottom), D2D1::Point2F(tableR.right, tableR.bottom), br, 1.0f);

    for (size_t i = 0; i < statusLayout_.entries.size(); ++i) {
        const auto& entry = statusLayout_.entries[i];
        const D2D1_RECT_F rowR = toScreen(entry.rowRect);
        const D2D1_RECT_F btnR = entry.hasActionBtn ? toScreen(entry.btnRect) : D2D1::RectF(rowR.right - 14.0f, rowR.top, rowR.right - 14.0f, rowR.bottom);

        if (i > 0) {
            br->SetColor(D2dUI::RgbaColor(255, 255, 255, 0.06f));
            dc->DrawLine(D2D1::Point2F(tableR.left + 12.0f, rowR.top), D2D1::Point2F(tableR.right - 12.0f, rowR.top), br, 1.0f);
        }

        if (entry.isHostRow) {
            const auto [pluginTone, pluginMeta] = ResolvePluginRowStatus(state_.status, str);
            const std::wstring pluginVer = state_.status.pluginVersion.empty() ? str.noVersion : state_.status.pluginVersion;
            D2dUI::DrawCompactStatusRow(
                dc, br, dwrite_, fmtTableTitle12Semi_.Get(), fmtTableMono11_5_.Get(), fmtCardStats11_.Get(), fmtButton11_5Semi_.Get(),
                rowR, btnR, pluginTone, str.rowPluginLabel, pluginVer, pluginMeta, str.shortCheckBtn,
                hoverId_ == ControlId::CheckPluginBtn,
                pressedId_ == ControlId::CheckPluginBtn,
                state_.status.pluginChecking || state_.status.pluginDownloading,
                pal, 1.0f, 18.0f);
        } else if (entry.statusRowIndex >= 0 && entry.statusRowIndex < static_cast<int>(state_.status.rows.size())) {
            const auto& row = state_.status.rows[entry.statusRowIndex];
            const D2dUI::StatusTone tone = ResolveDeclaredRowTone(row, state_.status.state, state_.locale);
            const std::wstring& primary = row.Value(state_.locale);
            const std::wstring& meta = row.Badge(state_.locale);
            const std::wstring& btnLabel = row.ActionLabel(state_.locale);
            D2dUI::DrawCompactStatusRow(
                dc, br, dwrite_, fmtTableTitle12Semi_.Get(), fmtTableMono11_5_.Get(), fmtCardStats11_.Get(), fmtButton11_5Semi_.Get(),
                rowR, btnR, tone, row.Label(state_.locale), primary, meta, btnLabel,
                hoverId_ == ControlId::StatusRowActionBtn && hoverIndex_ == entry.statusRowIndex,
                pressedId_ == ControlId::StatusRowActionBtn && pressedIndex_ == entry.statusRowIndex,
                row.actionBusy,
                pal, 1.0f, 18.0f);
        }
    }

    if (statusLayout_.showProgressStrip) {
        const D2D1_RECT_F stripR = toScreen(statusLayout_.progressStripRect);
        br->SetColor(D2dUI::RgbaColor(255, 255, 255, 0.06f));
        dc->DrawLine(D2D1::Point2F(stripR.left + 12.0f, stripR.top), D2D1::Point2F(stripR.right - 12.0f, stripR.top), br, 1.0f);

        float prog = -1.0f;
        std::wstring label;
        const size_t activeTabIdx = static_cast<size_t>(std::max(0, activeTab_));
        if (TabShowsHostUpdate(activeTabIdx) && state_.status.pluginDownloading) {
            prog = state_.status.pluginDownloadProgress;
            label = str.rowPluginLabel + L" · " + FormatDownloadProgressLabel(str, prog);
        } else {
            for (const auto& row : state_.status.rows) {
                if (static_cast<size_t>(row.tabIndex) == activeTabIdx && row.showProgress) {
                    prog = row.progress;
                    const std::wstring& pText = row.ProgressText(state_.locale);
                    label = pText.empty()
                        ? (row.Label(state_.locale) + L" · " + FormatDownloadProgressLabel(str, prog))
                        : (row.Label(state_.locale) + L" · " + pText);
                    break;
                }
            }
        }

        const D2D1_RECT_F textR = D2D1::RectF(stripR.left + 18.0f, stripR.top + 2.0f, stripR.right - 18.0f, stripR.top + 17.0f);
        br->SetColor(pal.accent);
        dc->DrawText(label.c_str(), static_cast<UINT32>(label.size()), fmtCardStats11_.Get(), textR, br);

        const D2D1_RECT_F barR = D2D1::RectF(stripR.left + 18.0f, stripR.bottom - 9.0f, stripR.right - 18.0f, stripR.bottom - 4.0f);
        if (D2dUI::DrawProgressBar(dc, br, barR, prog, pal, now)) {
            outAnimating = true;
        }
    }

    if (statusLayout_.showReloadBtn) {
        const D2D1_RECT_F reloadR = toScreen(statusLayout_.reloadBtnRect);
        D2dUI::DrawButton(
            dc, br, fmtButton12Semi_.Get(), reloadR, str.reloadBtn,
            D2dUI::ButtonVariant::Secondary,
            hoverId_ == ControlId::ReloadBtn,
            pressedId_ == ControlId::ReloadBtn,
            false, pal, 7.0f);
    }
}

void PluginPanelView::DrawInfoModal(
    ID2D1DeviceContext* dc,
    ID2D1SolidColorBrush* br,
    const D2dUI::AccentPalette& pal,
    const PluginPanelStrings& str) const
{
    if (!infoOpen_) return;

    // Dimmed overlay clipped to outer card rounded geometry.
    br->SetColor(D2dUI::RgbaColor(14, 16, 19, 0.72f));
    dc->FillRoundedRectangle(D2D1::RoundedRect(cardRect_, 22.0f, 22.0f), br);

    const D2D1_RECT_F box = infoLayout_.boxRect;
    br->SetColor(D2dUI::RgbaColor(33, 36, 40, 0.985f));
    dc->FillRoundedRectangle(D2D1::RoundedRect(box, 16.0f, 16.0f), br);
    br->SetColor(D2dUI::HexColor(0x777B7D));
    dc->DrawRoundedRectangle(D2D1::RoundedRect(box, 16.0f, 16.0f), br, 1.0f);

    // Header
    const std::wstring modalTitle = str.aboutTitlePrefix + ResolveHeaderTitle();
    const float maxTitleR = infoLayout_.checkUpdateBtnRect.left - 8.0f;
    const float titleW = D2dUI::MeasureWidth(dwrite_, fmtModalTitle14Semi_.Get(), modalTitle);
    const D2D1_RECT_F titleR = D2D1::RectF(box.left + 16.0f, box.top + 8.0f, std::min(maxTitleR, box.left + 16.0f + titleW + 4.0f), box.top + 34.0f);
    br->SetColor(D2dUI::HexColor(0xF9F9FA));
    dc->DrawText(modalTitle.c_str(), static_cast<UINT32>(modalTitle.size()), fmtModalTitle14Semi_.Get(), titleR, br);

    const std::wstring verStr = !state_.about.version.empty()
        ? (L"v" + state_.about.version)
        : (!state_.status.pluginVersion.empty() ? (L"v" + state_.status.pluginVersion) : L"");
    if (!verStr.empty()) {
        const float vw = D2dUI::MeasureWidth(dwrite_, fmtDirty10Semi_.Get(), verStr) + 12.0f;
        const D2D1_RECT_F vr = D2D1::RectF(titleR.right + 4.0f, box.top + 13.0f, std::min(maxTitleR, titleR.right + 4.0f + vw), box.top + 29.0f);
        if (vr.right > vr.left + 18.0f) {
            br->SetColor(pal.accentSubtle);
            dc->FillRoundedRectangle(D2D1::RoundedRect(vr, 4.0f, 4.0f), br);
            br->SetColor(pal.accentSubtleBorder);
            dc->DrawRoundedRectangle(D2D1::RoundedRect(vr, 4.0f, 4.0f), br, 1.0f);
            br->SetColor(pal.accent);
            dc->DrawText(verStr.c_str(), static_cast<UINT32>(verStr.size()), fmtDirty10Semi_.Get(), vr, br);
        }
    }

    D2dUI::DrawButton(
        dc, br, fmtButton11_5Semi_.Get(), infoLayout_.checkUpdateBtnRect, str.aboutCheckUpdateBtn,
        D2dUI::ButtonVariant::Secondary,
        hoverId_ == ControlId::InfoCheckUpdateBtn,
        pressedId_ == ControlId::InfoCheckUpdateBtn,
        state_.status.pluginChecking || state_.status.pluginDownloading, pal, 5.0f);

    {
        const bool hov = (hoverId_ == ControlId::InfoCloseBtn);
        const bool prs = (pressedId_ == ControlId::InfoCloseBtn);
        if (hov || prs) {
            br->SetColor(D2dUI::RgbaColor(255, 255, 255, prs ? 0.18f : 0.10f));
            dc->FillRoundedRectangle(D2D1::RoundedRect(infoLayout_.closeBtnRect, 5.0f, 5.0f), br);
        }
        if (geoClose_) {
            D2D1_MATRIX_3X2_F prev{};
            dc->GetTransform(&prev);
            const float cx = (infoLayout_.closeBtnRect.left + infoLayout_.closeBtnRect.right) * 0.5f;
            const float cy = (infoLayout_.closeBtnRect.top + infoLayout_.closeBtnRect.bottom) * 0.5f;
            dc->SetTransform(D2D1::Matrix3x2F::Scale(0.85f, 0.85f, D2D1::Point2F(6.0f, 6.0f)) *
                             D2D1::Matrix3x2F::Translation(cx - 6.0f, cy - 6.0f) * prev);
            br->SetColor(D2dUI::HexColor(0xCFD1D4));
            dc->DrawGeometry(geoClose_.Get(), br, 1.5f, roundStroke_.Get());
            dc->SetTransform(prev);
        }
    }

    const float headerLineY = box.top + 42.0f;
    br->SetColor(D2dUI::RgbaColor(255, 255, 255, 0.085f));
    dc->DrawLine(D2D1::Point2F(box.left, headerLineY), D2D1::Point2F(box.right, headerLineY), br, 1.0f);

    // Description paragraph
    const std::wstring& desc = state_.about.Description(state_.locale);
    const D2D1_RECT_F descR = D2D1::RectF(box.left + 16.0f, headerLineY + 10.0f, box.right - 16.0f, headerLineY + 66.0f);
    if (!desc.empty()) {
        br->SetColor(D2dUI::HexColor(0xCFD1D4));
        dc->DrawText(desc.c_str(), static_cast<UINT32>(desc.size()), fmtModalBody11_5Wrap_.Get(), descR, br);
    }

    // Dynamic metadata rows populated purely from plugin.json & host log path (up to 4 rows)
    struct MetaRow {
        std::wstring_view key;
        std::wstring_view val;
    };
    std::vector<MetaRow> rows;
    rows.reserve(4);
    if (!state_.about.license.empty()) rows.push_back({str.aboutLicenseLabel, state_.about.license});
    if (!state_.about.upstream.empty()) rows.push_back({str.aboutUpstreamLabel, state_.about.upstream});
    if (!state_.about.dataSource.empty()) rows.push_back({str.aboutDataSourceLabel, state_.about.dataSource});
    if (rows.size() < 3 && !state_.about.id.empty()) rows.push_back({str.aboutIdLabel, state_.about.id});
    if (!state_.about.logFilename.empty() && rows.size() < 4) rows.push_back({str.aboutLogLabel, state_.about.logFilename});

    float ry = headerLineY + 72.0f;
    if (!rows.empty()) {
        br->SetColor(D2dUI::RgbaColor(255, 255, 255, 0.085f));
        dc->DrawLine(D2D1::Point2F(box.left + 16.0f, ry), D2D1::Point2F(box.right - 16.0f, ry), br, 1.0f);

        constexpr float kMetaRowH = 26.0f;
        for (size_t i = 0; i < rows.size(); ++i) {
            const D2D1_RECT_F kR = D2D1::RectF(box.left + 16.0f, ry, box.left + 110.0f, ry + kMetaRowH);
            const D2D1_RECT_F vR = D2D1::RectF(box.left + 112.0f, ry, box.right - 16.0f, ry + kMetaRowH);
            br->SetColor(D2dUI::HexColor(0x8D96A0));
            dc->DrawText(rows[i].key.data(), static_cast<UINT32>(rows[i].key.size()), fmtCardBody11_5_.Get(), kR, br);
            br->SetColor(D2dUI::HexColor(0xF9F9FA));
            dc->DrawText(rows[i].val.data(), static_cast<UINT32>(rows[i].val.size()), fmtModalVal11_5Right_.Get(), vR, br);
            ry += kMetaRowH;
            br->SetColor(D2dUI::RgbaColor(255, 255, 255, (i + 1 == rows.size()) ? 0.085f : 0.055f));
            dc->DrawLine(D2D1::Point2F(box.left + 16.0f, ry), D2D1::Point2F(box.right - 16.0f, ry), br, 1.0f);
        }
    }

    // Action buttons
    D2dUI::DrawButton(
        dc, br, fmtButton11_5Semi_.Get(), infoLayout_.openDirBtnRect, str.aboutOpenDirBtn,
        D2dUI::ButtonVariant::Secondary,
        hoverId_ == ControlId::InfoOpenDirBtn,
        pressedId_ == ControlId::InfoOpenDirBtn,
        false, pal, 7.0f);
    D2dUI::DrawButton(
        dc, br, fmtButton11_5Semi_.Get(), infoLayout_.openLogBtnRect, str.aboutOpenLogBtn,
        D2dUI::ButtonVariant::Secondary,
        hoverId_ == ControlId::InfoOpenLogBtn,
        pressedId_ == ControlId::InfoOpenLogBtn,
        false, pal, 7.0f);
    D2dUI::DrawButton(
        dc, br, fmtButton11_5Semi_.Get(), infoLayout_.homepageBtnRect, str.aboutHomepageBtn,
        D2dUI::ButtonVariant::Primary,
        hoverId_ == ControlId::InfoHomepageBtn,
        pressedId_ == ControlId::InfoHomepageBtn,
        state_.about.homepageUrl.empty(), pal, 7.0f);
}

bool PluginPanelView::Render(ID2D1DeviceContext* dc, D2D1_SIZE_F) {
    EnsureResources();
    if (layoutDirty_) {
        RebuildLayout();
    }

    const auto now = std::chrono::steady_clock::now();
    if (!tickInitialized_) {
        tickInitialized_ = true;
        lastTickTime_ = now;
    }
    const double dt = std::clamp(std::chrono::duration<double>(now - lastTickTime_).count(), 0.001, 0.05);
    lastTickTime_ = now;

    bool anyAnim = false;
    masterSpring_.Step(dt);
    if (std::abs(masterSpring_.x - masterSpring_.target) > 0.001 || std::abs(masterSpring_.v) > 0.02) {
        anyAnim = true;
    }
    for (auto& [_, sp] : toggleSprings_) {
        sp.Step(dt);
        if (std::abs(sp.x - sp.target) > 0.001 || std::abs(sp.v) > 0.02) {
            anyAnim = true;
        }
    }
    if (EditingStringIndex() >= 0) {
        anyAnim = true;
    }

    const auto pal = D2dUI::GetPanelAccentPalette(state_.theme);
    const auto& str = GetStrings(state_.locale);
    const std::wstring headerTitle = ResolveHeaderTitle();
    auto* br = brushCache_.Get(dc, D2dUI::HexColor(0xFFFFFF));
    if (!br) return false;

    // 1. Dark-glass card shell (matches FooterView)
    D2dUI::DrawCardShell(dc, br, cardRect_);

    // 2. Header bar (becomes a subtle clickable plugin switcher pill when 2+ plugins are loaded)
    if (HasPluginSwitcher()) {
        const bool swHov = (hoverId_ == ControlId::PluginSwitcherTrigger);
        const bool swPrs = (pressedId_ == ControlId::PluginSwitcherTrigger);
        if (pluginSwitcherOpen_) {
            br->SetColor(pal.accentSubtle);
            dc->FillRoundedRectangle(D2D1::RoundedRect(headerTitleRect_, 7.0f, 7.0f), br);
            br->SetColor(pal.accentSubtleBorder);
            dc->DrawRoundedRectangle(D2D1::RoundedRect(headerTitleRect_, 7.0f, 7.0f), br, 1.0f);
        } else if (swHov || swPrs) {
            br->SetColor(D2dUI::RgbaColor(255, 255, 255, swPrs ? 0.14f : 0.085f));
            dc->FillRoundedRectangle(D2D1::RoundedRect(headerTitleRect_, 7.0f, 7.0f), br);
            br->SetColor(D2dUI::RgbaColor(255, 255, 255, 0.16f));
            dc->DrawRoundedRectangle(D2D1::RoundedRect(headerTitleRect_, 7.0f, 7.0f), br, 1.0f);
        }
        const D2D1_RECT_F textR = D2D1::RectF(headerTitleRect_.left + 6.0f, headerTitleRect_.top, headerTitleRect_.right - 18.0f, headerTitleRect_.bottom);
        br->SetColor(D2dUI::HexColor(0xF9F9FA));
        dc->DrawText(headerTitle.c_str(), static_cast<UINT32>(headerTitle.size()), fmtTitle17Semi_.Get(), textR, br);

        const float cx = headerTitleRect_.right - 10.0f;
        const float cy = (headerTitleRect_.top + headerTitleRect_.bottom) * 0.5f + 0.5f;
        const float dy = pluginSwitcherOpen_ ? -2.1f : 2.1f;
        br->SetColor(pluginSwitcherOpen_ ? pal.accent : D2dUI::HexColor(0x9AA2AB));
        dc->DrawLine(D2D1::Point2F(cx - 3.8f, cy - dy), D2D1::Point2F(cx, cy + dy), br, 1.45f, roundStroke_.Get());
        dc->DrawLine(D2D1::Point2F(cx, cy + dy), D2D1::Point2F(cx + 3.8f, cy - dy), br, 1.45f, roundStroke_.Get());
    } else {
        br->SetColor(D2dUI::HexColor(0xF9F9FA));
        dc->DrawText(headerTitle.c_str(), static_cast<UINT32>(headerTitle.size()), fmtTitle17Semi_.Get(), headerTitleRect_, br);
    }

    br->SetColor(D2dUI::RgbaColor(255, 255, 255, 0.145f));
    dc->FillRoundedRectangle(D2D1::RoundedRect(hotkeyBadgeRect_, 4.0f, 4.0f), br);
    br->SetColor(D2dUI::HexColor(0xCFD1D4));
    dc->DrawText(str.headerSubtitle.c_str(), static_cast<UINT32>(str.headerSubtitle.size()), fmtBadge11Semi_.Get(), hotkeyBadgeRect_, br);

    if (IsAnyDirtyLive()) {
        br->SetColor(pal.accentSubtle);
        dc->FillRoundedRectangle(D2D1::RoundedRect(dirtyPillRect_, 4.0f, 4.0f), br);
        br->SetColor(pal.accentSubtleBorder);
        dc->DrawRoundedRectangle(D2D1::RoundedRect(dirtyPillRect_, 4.0f, 4.0f), br, 1.0f);
        br->SetColor(pal.accent);
        dc->DrawText(str.dirtyBadge.c_str(), static_cast<UINT32>(str.dirtyBadge.size()), fmtDirty10Semi_.Get(), dirtyPillRect_, br);
    }

    if (HasMasterToggle()) {
        br->SetColor(D2dUI::HexColor(0xCFD1D4));
        dc->DrawText(str.masterEnabled.c_str(), static_cast<UINT32>(str.masterEnabled.size()), fmtEnable11_5_.Get(), masterLabelRect_, br);
        D2dUI::DrawCompactToggleSwitch(
            dc, br, masterToggleRect_, masterSpring_.x,
            hoverId_ == ControlId::MasterToggle,
            pressedId_ == ControlId::MasterToggle,
            1.0f);
    }

    // Header 'i' info icon button
    {
        const bool hov = (hoverId_ == ControlId::InfoBtn);
        const bool prs = (pressedId_ == ControlId::InfoBtn);
        if (infoOpen_) {
            br->SetColor(pal.accentSubtle);
            dc->FillRoundedRectangle(D2D1::RoundedRect(infoBtnRect_, 5.0f, 5.0f), br);
            br->SetColor(pal.accentSubtleBorder);
            dc->DrawRoundedRectangle(D2D1::RoundedRect(infoBtnRect_, 5.0f, 5.0f), br, 1.0f);
        } else if (prs || hov) {
            br->SetColor(D2dUI::RgbaColor(255, 255, 255, prs ? 0.208f : 0.125f));
            dc->FillRoundedRectangle(D2D1::RoundedRect(infoBtnRect_, 5.0f, 5.0f), br);
        }
        const float cx = (infoBtnRect_.left + infoBtnRect_.right) * 0.5f;
        const float cy = (infoBtnRect_.top + infoBtnRect_.bottom) * 0.5f;
        br->SetColor(infoOpen_ ? pal.accent : D2dUI::HexColor(0xCFD1D4));
        dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 6.2f, 6.2f), br, 1.4f);
        dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy - 2.6f), 0.95f, 0.95f), br);
        dc->DrawLine(D2D1::Point2F(cx, cy - 0.3f), D2D1::Point2F(cx, cy + 3.4f), br, 1.45f, roundStroke_.Get());
    }

    // Close 'x' button
    {
        const bool hov = (hoverId_ == ControlId::CloseBtn);
        const bool prs = (pressedId_ == ControlId::CloseBtn);
        if (prs || hov) {
            br->SetColor(D2dUI::RgbaColor(255, 255, 255, prs ? 0.208f : 0.125f));
            dc->FillRoundedRectangle(D2D1::RoundedRect(closeBtnRect_, 5.0f, 5.0f), br);
        }
        if (geoClose_) {
            D2D1_MATRIX_3X2_F prev{};
            dc->GetTransform(&prev);
            const float cx = (closeBtnRect_.left + closeBtnRect_.right) * 0.5f;
            const float cy = (closeBtnRect_.top + closeBtnRect_.bottom) * 0.5f;
            dc->SetTransform(D2D1::Matrix3x2F::Translation(cx - 6.0f, cy - 6.0f) * prev);
            br->SetColor(D2dUI::HexColor(0xF9F9FA));
            dc->DrawGeometry(geoClose_.Get(), br, 1.5f, roundStroke_.Get());
            dc->SetTransform(prev);
        }
    }

    // 3. Segmented tabs (hidden when plugin defines <= 1 tab)
    if (state_.tabs.size() > 1u) {
        std::vector<std::wstring> tabLabels;
        auto tabDots = std::make_unique<bool[]>(state_.tabs.size());
        tabLabels.reserve(state_.tabs.size());
        for (size_t i = 0; i < state_.tabs.size(); ++i) {
            tabLabels.push_back(state_.tabs[i].Label(state_.locale));
            tabDots[i] = IsTabDirtyLive(static_cast<uint32_t>(i));
        }
        const int hovTab = (hoverId_ == ControlId::TabBtn) ? hoverIndex_ : -1;
        const int prsTab = (pressedId_ == ControlId::TabBtn) ? pressedIndex_ : -1;
        D2dUI::DrawSegmentedTabs(
            dc, br, fmtTab12Semi_.Get(), segTrackRect_, tabLabels,
            activeTab_, hovTab, prsTab, pal, 1.0f,
            std::span<const bool>(tabDots.get(), state_.tabs.size()), dwrite_);
    }

    // 4. Clipped scrollable body
    dc->PushAxisAlignedClip(bodyViewportRect_, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    const float scrollY = CurrentScrollOffset();
    const auto toScreen = [&](D2D1_RECT_F r) {
        return D2D1::RectF(r.left, bodyViewportRect_.top + r.top - scrollY, r.right, bodyViewportRect_.top + r.bottom - scrollY);
    };

    if (statusLayout_.visible) {
        DrawStatusSection(dc, br, pal, str, now, anyAnim);
    }

    for (const auto& item : toggleLayouts_) {
        const auto& def = state_.settings[item.settingIndex];
        const D2D1_RECT_F rowR = toScreen(item.rowRect);
        if (rowR.bottom < bodyViewportRect_.top || rowR.top > bodyViewportRect_.bottom) continue;

        const bool enabled = IsSettingEnabled(state_, def);
        const bool hov = (hoverId_ == ControlId::ToggleRow && hoverIndex_ == item.settingIndex);
        const bool prs = (pressedId_ == ControlId::ToggleRow && pressedIndex_ == item.settingIndex);
        double springVal = def.defaultBool ? 1.0 : 0.0;
        if (auto it = toggleSprings_.find(def.id); it != toggleSprings_.end()) {
            springVal = it->second.x;
        }
        const std::wstring_view badge = def.requiresRestart ? std::wstring_view(str.restartBadge) : std::wstring_view{};
        D2dUI::DrawCompactToggleRow(
            dc, br, dwrite_, fmtRowTitle12_5_.Get(), fmtMicroBadge10Semi_.Get(),
            rowR, def.Title(state_.locale), badge, springVal, hov, prs, !enabled, pal);
    }

    for (const auto& grp : subGroupLayouts_) {
        const float divY = bodyViewportRect_.top + grp.dividerY - scrollY;
        br->SetColor(D2dUI::RgbaColor(255, 255, 255, 0.085f));
        dc->DrawLine(D2D1::Point2F(kCardLeft + kPadX, divY), D2D1::Point2F(kCardLeft + kCardWidth - kPadX, divY), br, 1.0f);

        const auto& pDef = state_.settings[grp.parentSettingIndex];
        const D2D1_RECT_F hdrR = toScreen(grp.headerRect);
        const bool pEnabled = IsSettingEnabled(state_, pDef);
        const bool pHov = (hoverId_ == ControlId::ToggleRow && hoverIndex_ == grp.parentSettingIndex);
        const bool pPrs = (pressedId_ == ControlId::ToggleRow && pressedIndex_ == grp.parentSettingIndex);
        double pSpring = pDef.defaultBool ? 1.0 : 0.0;
        if (auto it = toggleSprings_.find(pDef.id); it != toggleSprings_.end()) {
            pSpring = it->second.x;
        }
        D2dUI::DrawCompactToggleRow(
            dc, br, dwrite_, fmtSubGroup12Semi_.Get(), fmtMicroBadge10Semi_.Get(),
            hdrR, pDef.Title(state_.locale), {}, pSpring, pHov, pPrs, !pEnabled, pal, 1.0f, 4.0f);

        for (const auto& pill : grp.pills) {
            const auto& cDef = state_.settings[pill.settingIndex];
            const D2D1_RECT_F pr = toScreen(pill.rowRect);
            if (pr.bottom < bodyViewportRect_.top || pr.top > bodyViewportRect_.bottom) continue;

            const bool cEnabled = IsSettingEnabled(state_, cDef);
            const bool cVal = GetBoolValue(state_, cDef.id, cDef.defaultBool);
            const bool cHov = (hoverId_ == ControlId::TagPill && hoverIndex_ == pill.settingIndex);
            const bool cPrs = (pressedId_ == ControlId::TagPill && pressedIndex_ == pill.settingIndex);
            D2dUI::DrawStatusTagPill(
                dc, br, fmtTagPill12_.Get(), pr, cDef.Title(state_.locale),
                cVal, cHov, cPrs, !cEnabled, pal);
        }
    }

    for (const auto& item : selectLayouts_) {
        const auto& def = state_.settings[item.settingIndex];
        const D2D1_RECT_F labelR = toScreen(item.labelRect);
        const D2D1_RECT_F ctrlR = toScreen(item.controlRect);
        if (ctrlR.bottom < bodyViewportRect_.top || labelR.top > bodyViewportRect_.bottom) continue;

        const bool enabled = IsSettingEnabled(state_, def);
        br->SetColor(D2dUI::HexColor(0x8D96A0, enabled ? 1.0f : 0.42f));
        const std::wstring& title = def.Title(state_.locale);
        dc->DrawText(title.c_str(), static_cast<UINT32>(title.size()), fmtCardBody11_5_.Get(), labelR, br);

        const int32_t curVal = GetIntValue(state_, def.id, def.defaultInt);
        const int selIdx = FindSelectedOptionIndex(def, curVal);
        if (item.isDropdown) {
            const std::wstring_view selLabel = (selIdx >= 0 && selIdx < static_cast<int>(def.options.size()))
                ? std::wstring_view(def.options[selIdx].Label(state_.locale))
                : std::wstring_view{};
            const bool isOpen = (openDropdownSettingIndex_ == item.settingIndex);
            const bool hov = (hoverId_ == ControlId::DropdownTrigger && hoverIndex_ == item.settingIndex);
            D2dUI::DrawDropdownTrigger(
                dc, br, fmtRowTitle12_5_.Get(), roundStroke_.Get(), ctrlR, selLabel,
                isOpen, hov, !enabled, pal);
        } else {
            std::vector<std::wstring> labels;
            labels.reserve(def.options.size());
            for (const auto& opt : def.options) {
                labels.push_back(opt.Label(state_.locale));
            }
            int hovOpt = -1;
            int prsOpt = -1;
            if (hoverId_ == ControlId::SelectSegOption && (hoverIndex_ >> 8) == item.settingIndex) {
                hovOpt = hoverIndex_ & 0xFF;
            }
            if (pressedId_ == ControlId::SelectSegOption && (pressedIndex_ >> 8) == item.settingIndex) {
                prsOpt = pressedIndex_ & 0xFF;
            }
            D2dUI::DrawSegmentedTabs(
                dc, br, fmtTab12Semi_.Get(), ctrlR, labels,
                selIdx, enabled ? hovOpt : -1, enabled ? prsOpt : -1,
                pal, enabled ? 1.0f : 0.42f);
        }
    }

    for (const auto& item : sliderLayouts_) {
        const auto& def = state_.settings[item.settingIndex];
        const D2D1_RECT_F labelR = toScreen(item.labelRect);
        const D2D1_RECT_F trackR = toScreen(item.trackRect);
        if (trackR.bottom < bodyViewportRect_.top || labelR.top > bodyViewportRect_.bottom) continue;

        const bool enabled = IsSettingEnabled(state_, def);
        const float effAlpha = enabled ? 1.0f : 0.42f;
        const float curVal = GetFloatValue(state_, def.id, def.defaultFloat);
        const float span = std::max(0.0001f, def.maxValue - def.minValue);
        const float ratio = std::clamp((curVal - def.minValue) / span, 0.0f, 1.0f);

        br->SetColor(D2dUI::HexColor(0xF9F9FA, effAlpha));
        const std::wstring& title = def.Title(state_.locale);
        dc->DrawText(title.c_str(), static_cast<UINT32>(title.size()), fmtRowTitle12_5_.Get(), labelR, br);

        if (std::abs(curVal - def.defaultFloat) > def.step * 0.01f) {
            const bool hov = (hoverId_ == ControlId::SliderResetBadge && hoverIndex_ == item.settingIndex);
            const bool prs = (pressedId_ == ControlId::SliderResetBadge && pressedIndex_ == item.settingIndex);
            D2dUI::DrawResetBadge(
                dc, br, fmtMicroBadge10Semi_.Get(), toScreen(item.resetRect),
                str.resetItemBadge, enabled && hov, enabled && prs, pal.accent, effAlpha);
        }

        const std::wstring valText = FormatFloatValue(curVal, def.step);
        br->SetColor(D2dUI::HexColor(0xCFD1D4, effAlpha));
        dc->DrawText(valText.c_str(), static_cast<UINT32>(valText.size()), fmtSliderVal11_5Right_.Get(), toScreen(item.valueRect), br);

        const bool dragging = (draggingSliderSettingIndex_ == item.settingIndex);
        D2dUI::DrawModernSlider(dc, br, trackR, ratio, dragging, pal.accent, effAlpha);
    }

    for (const auto& item : stepperLayouts_) {
        const auto& def = state_.settings[item.settingIndex];
        const D2D1_RECT_F rowR = toScreen(item.rowRect);
        if (rowR.bottom < bodyViewportRect_.top || rowR.top > bodyViewportRect_.bottom) continue;

        const bool enabled = IsSettingEnabled(state_, def);
        const float effAlpha = enabled ? 1.0f : 0.42f;
        const D2D1_RECT_F titleR = D2D1::RectF(rowR.left + 2.0f, rowR.top, toScreen(item.boxRect).left - 8.0f, rowR.bottom);
        br->SetColor(D2dUI::HexColor(0xF9F9FA, effAlpha));
        const std::wstring& title = def.Title(state_.locale);
        dc->DrawText(title.c_str(), static_cast<UINT32>(title.size()), fmtRowTitle12_5_.Get(), titleR, br);

        const int32_t curVal = GetIntValue(state_, def.id, def.defaultInt);
        const std::wstring valStr = std::to_wstring(curVal);
        D2dUI::DrawStepperControl(
            dc, br, fmtStepperVal12_.Get(), fmtStepperBtn13Bold_.Get(),
            toScreen(item.boxRect), toScreen(item.minusRect), toScreen(item.plusRect), valStr,
            hoverId_ == ControlId::StepperMinus && hoverIndex_ == item.settingIndex,
            pressedId_ == ControlId::StepperMinus && pressedIndex_ == item.settingIndex,
            hoverId_ == ControlId::StepperPlus && hoverIndex_ == item.settingIndex,
            pressedId_ == ControlId::StepperPlus && pressedIndex_ == item.settingIndex,
            !enabled);
    }

    for (const auto& item : stringLayouts_) {
        const auto& def = state_.settings[item.settingIndex];
        const D2D1_RECT_F labelR = toScreen(item.labelRect);
        const D2D1_RECT_F inputR = toScreen(item.inputRect);
        if (inputR.bottom < bodyViewportRect_.top || labelR.top > bodyViewportRect_.bottom) continue;

        const bool enabled = IsSettingEnabled(state_, def);
        br->SetColor(D2dUI::HexColor(0xCFD1D4, enabled ? 1.0f : 0.42f));
        const std::wstring& title = def.Title(state_.locale);
        dc->DrawText(title.c_str(), static_cast<UINT32>(title.size()), fmtCardBody11_5_.Get(), labelR, br);

        const auto editIt = stringEdits_.find(def.id);
        static const D2dUI::TextEditState kEmptyEdit{};
        const auto& edit = (editIt != stringEdits_.end()) ? editIt->second : kEmptyEdit;
        const std::wstring displayText = edit.focused ? edit.text : GetStringValue(state_, def.id);
        const bool hov = (hoverId_ == ControlId::StringInput && hoverIndex_ == item.settingIndex);
        D2dUI::DrawTextInputBox(
            dc, dwrite_, fmtInput11_5_.Get(), br, edit, inputR,
            displayText, def.Placeholder(state_.locale), hov, !enabled, pal, now);
    }

    dc->PopAxisAlignedClip();

    D2dUI::DrawScrollTrack(dc, br, bodyViewportRect_, contentHeight_, scrollY, false, false, 1.0f, 4.0f, 5.0f, 4.0f);

    // 5. Footer action buttons
    D2dUI::DrawActionButtons(
        dc, br, fmtAction13Semi_.Get(), fmtAction13_.Get(),
        saveBtnRect_, resetAllBtnRect_, str.saveBtn, str.resetBtn,
        hoverId_ == ControlId::SaveBtn, pressedId_ == ControlId::SaveBtn,
        hoverId_ == ControlId::ResetAllBtn, pressedId_ == ControlId::ResetAllBtn,
        pal.accent);

    // 6. Overlays (Plugin switcher, Dropdown popup & Info modal sit beneath top toast)
    if (switcherLayout_.open && HasPluginSwitcher()) {
        std::vector<std::wstring_view> labels;
        labels.reserve(state_.plugins.size());
        int selIdx = -1;
        for (size_t i = 0; i < state_.plugins.size(); ++i) {
            labels.push_back(state_.plugins[i].Label(state_.locale));
            if (state_.plugins[i].id == state_.pluginId) {
                selIdx = static_cast<int>(i);
            }
        }
        const int hovIdx = (hoverId_ == ControlId::PluginSwitcherItem) ? hoverIndex_ : -1;
        D2dUI::DrawDropdownPopup(
            dc, br, fmtRowTitle12_5_.Get(), roundStroke_.Get(),
            switcherLayout_.popupRect, labels, selIdx, hovIdx, pal, 28.0f, 4.0f);
    }
    if (dropdownLayout_.settingIndex >= 0 && dropdownLayout_.settingIndex < static_cast<int>(state_.settings.size())) {
        const auto& def = state_.settings[dropdownLayout_.settingIndex];
        std::vector<std::wstring_view> labels;
        labels.reserve(def.options.size());
        for (const auto& opt : def.options) {
            labels.push_back(opt.Label(state_.locale));
        }
        const int selIdx = FindSelectedOptionIndex(def, GetIntValue(state_, def.id, def.defaultInt));
        const int hovIdx = (hoverId_ == ControlId::DropdownItem) ? hoverIndex_ : -1;
        D2dUI::DrawDropdownPopup(
            dc, br, fmtRowTitle12_5_.Get(), roundStroke_.Get(),
            dropdownLayout_.popupRect, labels, selIdx, hovIdx, pal, 26.0f, 4.0f);
    }
    DrawInfoModal(dc, br, pal, str);
    const bool toastAnim = toast_.StepAndDraw(dc, dwrite_, fmtToast12Semi_.Get(), br, cardRect_, now);
    contextMenu_.Draw(dc, br, fmtMenu12_5_.Get(), str.contextClose, hoverId_ == ControlId::ContextCloseItem);
    const bool tipAnim = (infoOpen_ || pluginSwitcherOpen_ || openDropdownSettingIndex_ >= 0)
        ? false
        : tooltip_.StepAndDraw(dc, dwrite_, fmtTooltip11_.Get(), br, kCanvasWidth, now);

    return anyAnim || tipAnim || toastAnim;
}

const PluginPanelView::HitZone* PluginPanelView::HitTest(D2D1_POINT_2F pt) const {
    for (const auto& z : hitZones_) {
        if (D2dUI::ContainsPt(z.rect, pt)) return &z;
    }
    return nullptr;
}

void PluginPanelView::ShowTooltipForZone(const HitZone* zone) {
    if (infoOpen_ || !zone || zone->tooltip.empty()) {
        tooltip_.Hide();
        return;
    }
    tooltip_.Show(zone->tooltip, zone->rect, kCanvasWidth, zone->tooltipBottom);
}

void PluginPanelView::HideTooltip() {
    tooltip_.Hide();
}

void PluginPanelView::UpdateHover(D2D1_POINT_2F pt) {
    const HitZone* zone = HitTest(pt);
    const ControlId nextId = zone ? zone->id : ControlId::None;
    const int nextIndex = zone ? zone->index : -1;
    const bool changed = (hoverId_ != nextId || hoverIndex_ != nextIndex);
    hoverId_ = nextId;
    hoverIndex_ = nextIndex;

    const bool prevTipVis = tooltip_.visible;
    const std::wstring prevTipText = tooltip_.text;
    ShowTooltipForZone(zone);
    if (changed || prevTipVis != tooltip_.visible || prevTipText != tooltip_.text) {
        RequestRender();
    }
}

void PluginPanelView::OpenContextMenu(D2D1_POINT_2F pt) {
    contextMenu_.Open(pt, kCanvasWidth, kCanvasHeight);
    RebuildLayout();
    NotifyLayoutChanged();
    RequestRender();
}

void PluginPanelView::CloseContextMenu() {
    if (!contextMenu_.Close()) return;
    RebuildLayout();
    NotifyLayoutChanged();
    RequestRender();
}

int PluginPanelView::EditingStringIndex() const {
    for (int i = 0; i < static_cast<int>(state_.settings.size()); ++i) {
        const auto& def = state_.settings[i];
        if (def.type != GKM_PLUGIN_SETTING_STRING) continue;
        if (auto it = stringEdits_.find(def.id); it != stringEdits_.end() && it->second.focused) {
            return i;
        }
    }
    return -1;
}

void PluginPanelView::BeginStringEdit(int settingIndex) {
    if (settingIndex < 0 || settingIndex >= static_cast<int>(state_.settings.size())) return;
    const auto& def = state_.settings[settingIndex];
    if (def.type != GKM_PLUGIN_SETTING_STRING || !IsSettingEnabled(state_, def)) return;

    const bool wasEditing = (EditingStringIndex() >= 0);
    BlurAllStringEdits(true, false);

    auto& edit = stringEdits_[def.id];
    edit.BeginFocus(GetStringValue(state_, def.id));
    if (!wasEditing && callbacks_.onInputFocus) {
        callbacks_.onInputFocus(true);
    }
    RequestRender();
}

void PluginPanelView::CommitStringEdit(int settingIndex, bool blurAfter, bool notifyFocusLoss) {
    if (settingIndex < 0 || settingIndex >= static_cast<int>(state_.settings.size())) return;
    const auto& def = state_.settings[settingIndex];
    auto it = stringEdits_.find(def.id);
    if (it == stringEdits_.end()) return;

    state_.stringValues[def.id] = it->second.text;
    if (blurAfter) {
        it->second.Blur(it->second.text);
        if (notifyFocusLoss && EditingStringIndex() < 0 && callbacks_.onInputFocus) {
            callbacks_.onInputFocus(false);
        }
    }
    RequestRender();
}

void PluginPanelView::CancelStringEdit(int settingIndex, bool notifyFocusLoss) {
    if (settingIndex < 0 || settingIndex >= static_cast<int>(state_.settings.size())) return;
    const auto& def = state_.settings[settingIndex];
    auto it = stringEdits_.find(def.id);
    if (it == stringEdits_.end()) return;

    it->second.Blur(GetStringValue(state_, def.id));
    if (notifyFocusLoss && EditingStringIndex() < 0 && callbacks_.onInputFocus) {
        callbacks_.onInputFocus(false);
    }
    RequestRender();
}

void PluginPanelView::BlurAllStringEdits(bool commit, bool notifyFocusLoss) {
    const bool wasEditing = (EditingStringIndex() >= 0);
    for (int i = 0; i < static_cast<int>(state_.settings.size()); ++i) {
        const auto& def = state_.settings[i];
        if (def.type != GKM_PLUGIN_SETTING_STRING) continue;
        auto it = stringEdits_.find(def.id);
        if (it == stringEdits_.end() || !it->second.focused) continue;
        if (commit) {
            CommitStringEdit(i, true, false);
        } else {
            CancelStringEdit(i, false);
        }
    }
    if (wasEditing && notifyFocusLoss && EditingStringIndex() < 0 && callbacks_.onInputFocus) {
        callbacks_.onInputFocus(false);
    }
}

bool PluginPanelView::HandleStringKeyDown(HWND hwnd, WPARAM vk) {
    const int idx = EditingStringIndex();
    if (idx < 0) return false;
    const auto& def = state_.settings[idx];
    auto& edit = stringEdits_[def.id];

    const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    const bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0;

    if (vk == VK_F11 && ctrl && !shift && !alt) {
        BlurAllStringEdits(true);
        HideTooltip();
        if (callbacks_.onClose) callbacks_.onClose();
        return true;
    }
    if (vk == VK_RETURN) {
        CommitStringEdit(idx, true);
        return true;
    }
    if (vk == VK_ESCAPE) {
        CancelStringEdit(idx);
        return true;
    }

    bool textChanged = false;
    if (D2dUI::HandleTextInputClipboard(hwnd, vk, ctrl, edit, textChanged, kMaxStringLen)) {
        (void)textChanged;
        RequestRender();
        return true;
    }

    if (edit.HandleNavigationKey(vk, ctrl, textChanged)) {
        (void)textChanged;
        RequestRender();
        return true;
    }
    return true;
}

bool PluginPanelView::HandleStringChar(wchar_t ch) {
    const int idx = EditingStringIndex();
    if (idx < 0) return false;
    if (ch < 0x20 || ch == 0x7F) return true;

    const auto& def = state_.settings[idx];
    auto& edit = stringEdits_[def.id];
    edit.DeleteSelection();
    if (edit.text.size() < kMaxStringLen) {
        edit.text.insert(edit.caret, 1, ch);
        ++edit.caret;
        edit.blinkOrigin = std::chrono::steady_clock::now();
        RequestRender();
    }
    return true;
}

void PluginPanelView::UpdateSliderFromPoint(int settingIndex, float xDip) {
    if (settingIndex < 0 || settingIndex >= static_cast<int>(state_.settings.size())) return;
    const auto& def = state_.settings[settingIndex];
    if (def.type != GKM_PLUGIN_SETTING_DECIMAL || !IsSettingEnabled(state_, def)) return;

    for (const auto& item : sliderLayouts_) {
        if (item.settingIndex != settingIndex) continue;
        const float usable = std::max(1.0f, (item.trackRect.right - item.trackRect.left) - 26.0f);
        const float ratio = std::clamp((xDip - (item.trackRect.left + 13.0f)) / usable, 0.0f, 1.0f);
        const float raw = def.minValue + ratio * (def.maxValue - def.minValue);
        const float snapped = (def.step > 0.0f)
            ? D2dUI::SnapByStep(raw, def.minValue, def.maxValue, def.step)
            : std::clamp(raw, def.minValue, def.maxValue);
        if (std::abs(GetFloatValue(state_, def.id, def.defaultFloat) - snapped) > 0.0001f) {
            state_.floatValues[def.id] = snapped;
            RebuildLayout();
            NotifyLayoutChanged();
            RequestRender();
        }
        return;
    }
}

void PluginPanelView::StepIntegerSetting(int settingIndex, int direction) {
    if (settingIndex < 0 || settingIndex >= static_cast<int>(state_.settings.size())) return;
    const auto& def = state_.settings[settingIndex];
    if (def.type != GKM_PLUGIN_SETTING_INTEGER || !IsSettingEnabled(state_, def)) return;

    const int32_t step = std::max<int32_t>(1, static_cast<int32_t>(std::lround(def.step)));
    const int32_t minV = static_cast<int32_t>(std::lround(def.minValue));
    const int32_t maxV = (def.maxValue > def.minValue)
        ? static_cast<int32_t>(std::lround(def.maxValue))
        : std::numeric_limits<int32_t>::max();
    const int32_t cur = GetIntValue(state_, def.id, def.defaultInt);
    const int32_t next = std::clamp(cur + direction * step, minV, maxV);
    if (next != cur) {
        state_.intValues[def.id] = next;
        RequestRender();
    }
}

void PluginPanelView::CloseDropdown() {
    if (openDropdownSettingIndex_ < 0) return;
    openDropdownSettingIndex_ = -1;
    RebuildLayout();
    NotifyLayoutChanged();
    RequestRender();
}

void PluginPanelView::ClosePluginSwitcher() {
    if (!pluginSwitcherOpen_) return;
    pluginSwitcherOpen_ = false;
    RebuildLayout();
    NotifyLayoutChanged();
    RequestRender();
}

HCURSOR PluginPanelView::QueryCursor(D2D1_POINT_2F ptDip) const {
    const HitZone* zone = HitTest(ptDip);
    if (zone && zone->id == ControlId::StringInput && zone->index >= 0 && zone->index < static_cast<int>(state_.settings.size())) {
        if (IsSettingEnabled(state_, state_.settings[zone->index])) {
            return cursorIBeam_;
        }
    }
    return cursorArrow_;
}

bool PluginPanelView::HandleInput(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, D2D1_POINT_2F ptDip) {
    (void)lParam;

    if (msg == WM_MOUSEMOVE) {
        if (draggingSliderSettingIndex_ >= 0) {
            UpdateSliderFromPoint(draggingSliderSettingIndex_, ptDip.x);
            return true;
        }
        if (pendingDrag_) {
            if (std::hypot(ptDip.x - dragDownPt_.x, ptDip.y - dragDownPt_.y) >= 3.0f) {
                pendingDrag_ = false;
                if (callbacks_.onDragStart) callbacks_.onDragStart();
            }
            return true;
        }
        UpdateHover(ptDip);
        return true;
    }

    if (msg == WM_MOUSELEAVE) {
        hoverId_ = ControlId::None;
        hoverIndex_ = -1;
        HideTooltip();
        RequestRender();
        return true;
    }

    if (msg == WM_CAPTURECHANGED) {
        pendingDrag_ = false;
        draggingSliderSettingIndex_ = -1;
        pressedId_ = ControlId::None;
        pressedIndex_ = -1;
        RequestRender();
        return true;
    }

    if (msg == WM_RBUTTONDOWN) {
        if (infoOpen_) {
            infoOpen_ = false;
            RebuildLayout();
            NotifyLayoutChanged();
            RequestRender();
            return true;
        }
        if (D2dUI::ContainsPt(cardRect_, ptDip)) {
            BlurAllStringEdits(true);
            OpenContextMenu(ptDip);
            return true;
        }
        return false;
    }

    if (msg == WM_LBUTTONDOWN) {
        const HitZone* zone = HitTest(ptDip);
        if (contextMenu_.visible && (!zone || zone->id != ControlId::ContextCloseItem)) {
            CloseContextMenu();
        }
        if (!zone) {
            BlurAllStringEdits(true);
            return false;
        }
        if (zone->id != ControlId::StringInput) {
            BlurAllStringEdits(true);
        }
        if (zone->id == ControlId::StringInput) {
            BeginStringEdit(zone->index);
            return true;
        }
        if (zone->id == ControlId::SliderTrack) {
            draggingSliderSettingIndex_ = zone->index;
            UpdateSliderFromPoint(zone->index, ptDip.x);
            return true;
        }
        if (zone->id == ControlId::CardDrag) {
            pendingDrag_ = true;
            dragDownPt_ = ptDip;
            return true;
        }

        pressedId_ = zone->id;
        pressedIndex_ = zone->index;
        RequestRender();
        return true;
    }

    if (msg == WM_LBUTTONUP) {
        pendingDrag_ = false;
        if (draggingSliderSettingIndex_ >= 0) {
            draggingSliderSettingIndex_ = -1;
            RequestRender();
            return true;
        }
        const ControlId clicked = pressedId_;
        const int clickedIndex = pressedIndex_;
        pressedId_ = ControlId::None;
        pressedIndex_ = -1;

        const HitZone* zone = HitTest(ptDip);
        if (zone && zone->id == clicked && zone->index == clickedIndex) {
            const auto& str = GetStrings(state_.locale);
            switch (clicked) {
            case ControlId::PluginSwitcherTrigger:
                if (HasPluginSwitcher()) {
                    BlurAllStringEdits(true);
                    HideTooltip();
                    openDropdownSettingIndex_ = -1;
                    pluginSwitcherOpen_ = !pluginSwitcherOpen_;
                    RebuildLayout();
                    NotifyLayoutChanged();
                }
                break;
            case ControlId::PluginSwitcherItem:
                if (clickedIndex >= 0 && clickedIndex < static_cast<int>(state_.plugins.size())) {
                    const std::string chosenId = state_.plugins[clickedIndex].id;
                    ClosePluginSwitcher();
                    if (chosenId != state_.pluginId && callbacks_.onSelectPlugin) {
                        callbacks_.onSelectPlugin(chosenId);
                    }
                } else {
                    ClosePluginSwitcher();
                }
                break;
            case ControlId::PluginSwitcherBackdrop:
                ClosePluginSwitcher();
                break;
            case ControlId::InfoBtn:
                BlurAllStringEdits(true);
                HideTooltip();
                pluginSwitcherOpen_ = false;
                openDropdownSettingIndex_ = -1;
                infoOpen_ = !infoOpen_;
                RebuildLayout();
                NotifyLayoutChanged();
                break;
            case ControlId::InfoCloseBtn:
                infoOpen_ = false;
                RebuildLayout();
                NotifyLayoutChanged();
                break;
            case ControlId::InfoCheckUpdateBtn:
                if (!state_.status.pluginChecking && !state_.status.pluginDownloading && callbacks_.onCheckPluginUpdate) {
                    callbacks_.onCheckPluginUpdate();
                    TriggerToast(str.pluginCheckStartedToast);
                }
                break;
            case ControlId::InfoBackdrop:
                if (!D2dUI::ContainsPt(infoLayout_.boxRect, ptDip)) {
                    infoOpen_ = false;
                    RebuildLayout();
                    NotifyLayoutChanged();
                }
                break;
            case ControlId::InfoOpenDirBtn:
                if (callbacks_.onOpenDir) callbacks_.onOpenDir();
                break;
            case ControlId::InfoOpenLogBtn:
                if (callbacks_.onOpenLog) callbacks_.onOpenLog();
                break;
            case ControlId::InfoHomepageBtn:
                if (state_.about.homepageUrl.empty()) {
                    TriggerToast(str.aboutNoHomepageToast);
                } else if (callbacks_.onOpenHomepage) {
                    callbacks_.onOpenHomepage();
                }
                break;
            case ControlId::MasterToggle:
                if (HasMasterToggle()) {
                    const bool next = !GetBoolValue(state_, kMasterSettingId, true);
                    state_.boolValues[kMasterSettingId] = next;
                    masterSpring_.AnimateTo(next ? 1.0 : 0.0);
                    if (auto it = toggleSprings_.find(kMasterSettingId); it != toggleSprings_.end()) {
                        it->second.AnimateTo(next ? 1.0 : 0.0);
                    }
                    RequestRender();
                }
                break;
            case ControlId::CloseBtn:
            case ControlId::ContextCloseItem:
                CloseContextMenu();
                HideTooltip();
                BlurAllStringEdits(true);
                if (callbacks_.onClose) callbacks_.onClose();
                break;
            case ControlId::TabBtn:
                if (clickedIndex >= 0 && clickedIndex < static_cast<int>(state_.tabs.size()) && activeTab_ != clickedIndex) {
                    BlurAllStringEdits(true);
                    activeTab_ = clickedIndex;
                    RebuildLayout();
                    NotifyLayoutChanged();
                }
                break;
            case ControlId::ToggleRow:
            case ControlId::TagPill:
                if (clickedIndex >= 0 && clickedIndex < static_cast<int>(state_.settings.size())) {
                    const auto& def = state_.settings[clickedIndex];
                    if (IsSettingEnabled(state_, def)) {
                        const bool next = !GetBoolValue(state_, def.id, def.defaultBool);
                        state_.boolValues[def.id] = next;
                        toggleSprings_[def.id].AnimateTo(next ? 1.0 : 0.0);
                    }
                }
                break;
            case ControlId::SelectSegOption: {
                const int sIdx = clickedIndex >> 8;
                const int oIdx = clickedIndex & 0xFF;
                if (sIdx >= 0 && sIdx < static_cast<int>(state_.settings.size())) {
                    const auto& def = state_.settings[sIdx];
                    if (IsSettingEnabled(state_, def) && oIdx >= 0 && oIdx < static_cast<int>(def.options.size())) {
                        state_.intValues[def.id] = def.options[oIdx].value;
                    }
                }
                break;
            }
            case ControlId::DropdownTrigger:
                if (clickedIndex >= 0 && clickedIndex < static_cast<int>(state_.settings.size())) {
                    if (IsSettingEnabled(state_, state_.settings[clickedIndex])) {
                        openDropdownSettingIndex_ = (openDropdownSettingIndex_ == clickedIndex) ? -1 : clickedIndex;
                        RebuildLayout();
                        NotifyLayoutChanged();
                    }
                }
                break;
            case ControlId::DropdownItem:
                if (openDropdownSettingIndex_ >= 0 && openDropdownSettingIndex_ < static_cast<int>(state_.settings.size())) {
                    const auto& def = state_.settings[openDropdownSettingIndex_];
                    if (clickedIndex >= 0 && clickedIndex < static_cast<int>(def.options.size())) {
                        state_.intValues[def.id] = def.options[clickedIndex].value;
                    }
                }
                CloseDropdown();
                break;
            case ControlId::DropdownBackdrop:
                CloseDropdown();
                break;
            case ControlId::SliderResetBadge:
                if (clickedIndex >= 0 && clickedIndex < static_cast<int>(state_.settings.size())) {
                    const auto& def = state_.settings[clickedIndex];
                    if (IsSettingEnabled(state_, def)) {
                        state_.floatValues[def.id] = def.defaultFloat;
                        RebuildLayout();
                        NotifyLayoutChanged();
                    }
                }
                break;
            case ControlId::StepperMinus:
                StepIntegerSetting(clickedIndex, -1);
                break;
            case ControlId::StepperPlus:
                StepIntegerSetting(clickedIndex, 1);
                break;
            case ControlId::CheckPluginBtn:
                if (!state_.status.pluginChecking && !state_.status.pluginDownloading && callbacks_.onCheckPluginUpdate) {
                    callbacks_.onCheckPluginUpdate();
                    TriggerToast(str.pluginCheckStartedToast);
                }
                break;
            case ControlId::StatusRowActionBtn:
                if (clickedIndex >= 0 && clickedIndex < static_cast<int>(state_.status.rows.size())) {
                    const auto& row = state_.status.rows[clickedIndex];
                    if (!row.actionBusy && !row.id.empty() && callbacks_.onInvokeAction) {
                        callbacks_.onInvokeAction(row.id);
                    }
                }
                break;
            case ControlId::ReloadBtn:
                if (callbacks_.onReload) {
                    callbacks_.onReload();
                    TriggerToast(str.reloadedToast);
                }
                break;
            case ControlId::SaveBtn:
                BlurAllStringEdits(true);
                if (callbacks_.onSave) {
                    PluginSavedValues saved{};
                    saved.boolValues = state_.boolValues;
                    saved.intValues = state_.intValues;
                    saved.floatValues = state_.floatValues;
                    saved.stringValues = state_.stringValues;
                    callbacks_.onSave(saved);
                }
                state_.savedBoolValues = state_.boolValues;
                state_.savedIntValues = state_.intValues;
                state_.savedFloatValues = state_.floatValues;
                state_.savedStringValues = state_.stringValues;
                TriggerToast(str.savedToast);
                break;
            case ControlId::ResetAllBtn:
                BlurAllStringEdits(false);
                CloseDropdown();
                for (const auto& def : state_.settings) {
                    if (def.type == GKM_PLUGIN_SETTING_BOOLEAN) {
                        state_.boolValues[def.id] = def.defaultBool;
                        state_.savedBoolValues[def.id] = def.defaultBool;
                    } else if (def.type == GKM_PLUGIN_SETTING_INTEGER || def.type == GKM_PLUGIN_SETTING_SELECT) {
                        state_.intValues[def.id] = def.defaultInt;
                        state_.savedIntValues[def.id] = def.defaultInt;
                    } else if (def.type == GKM_PLUGIN_SETTING_DECIMAL) {
                        state_.floatValues[def.id] = def.defaultFloat;
                        state_.savedFloatValues[def.id] = def.defaultFloat;
                    } else if (def.type == GKM_PLUGIN_SETTING_STRING) {
                        state_.stringValues[def.id] = def.defaultString;
                        state_.savedStringValues[def.id] = def.defaultString;
                        stringEdits_[def.id].text = def.defaultString;
                    }
                }
                SyncSprings(false);
                RebuildLayout();
                NotifyLayoutChanged();
                if (callbacks_.onResetAll) {
                    callbacks_.onResetAll();
                }
                TriggerToast(str.resetToast);
                break;
            default:
                break;
            }
        }
        RequestRender();
        return true;
    }

    if (msg == WM_MOUSEWHEEL) {
        if (infoOpen_ || pluginSwitcherOpen_ || openDropdownSettingIndex_ >= 0) return true;
        if (!D2dUI::ContainsPt(bodyViewportRect_, ptDip)) return false;
        const float viewH = bodyViewportRect_.bottom - bodyViewportRect_.top;
        if (contentHeight_ <= viewH + 0.5f) return false;

        const short deltaZ = GET_WHEEL_DELTA_WPARAM(wParam);
        const float dir = (deltaZ > 0) ? -1.0f : 1.0f;
        SetCurrentScrollOffset(CurrentScrollOffset() + dir * kScrollWheelStep);
        RebuildLayout();
        NotifyLayoutChanged();
        UpdateHover(ptDip);
        RequestRender();
        return true;
    }

    if (msg == WM_KEYDOWN) {
        if (EditingStringIndex() >= 0) {
            return HandleStringKeyDown(hwnd, wParam);
        }
        if (wParam == VK_ESCAPE) {
            if (pluginSwitcherOpen_) {
                ClosePluginSwitcher();
                return true;
            }
            if (openDropdownSettingIndex_ >= 0) {
                CloseDropdown();
                return true;
            }
            if (infoOpen_) {
                infoOpen_ = false;
                RebuildLayout();
                NotifyLayoutChanged();
                RequestRender();
                return true;
            }
            if (contextMenu_.visible) {
                CloseContextMenu();
                return true;
            }
            HideTooltip();
            if (callbacks_.onClose) callbacks_.onClose();
            return true;
        }
        return false;
    }

    if (msg == WM_CHAR) {
        if (EditingStringIndex() >= 0) {
            return HandleStringChar(static_cast<wchar_t>(wParam));
        }
        return false;
    }

    return false;
}

void PluginPanelView::CollectHitRects(std::vector<D2D1_RECT_F>& outHitRects) const {
    outHitRects.clear();
    outHitRects.push_back(cardRect_);
    if (switcherLayout_.open) {
        outHitRects.push_back(switcherLayout_.popupRect);
    }
    if (dropdownLayout_.settingIndex >= 0) {
        outHitRects.push_back(dropdownLayout_.popupRect);
    }
    if (contextMenu_.visible) {
        outHitRects.push_back(contextMenu_.rect);
    }
}

bool PluginPanelView::IsSettingDirtyLive(const PluginSettingDef& def) const {
    if (def.type == GKM_PLUGIN_SETTING_STRING) {
        if (auto editIt = stringEdits_.find(def.id); editIt != stringEdits_.end() && editIt->second.focused) {
            auto savedIt = state_.savedStringValues.find(def.id);
            const std::wstring& saved = (savedIt != state_.savedStringValues.end()) ? savedIt->second : def.defaultString;
            return editIt->second.text != saved;
        }
    }
    return IsSettingDirty(state_, def);
}

bool PluginPanelView::IsTabDirtyLive(uint32_t tabIndex) const {
    for (const auto& def : state_.settings) {
        if (def.id == "enabled") continue;
        if (def.tabIndex == tabIndex && IsSettingDirtyLive(def)) {
            return true;
        }
    }
    return false;
}

bool PluginPanelView::IsAnyDirtyLive() const {
    for (const auto& def : state_.settings) {
        if (IsSettingDirtyLive(def)) return true;
    }
    return false;
}

void PluginPanelView::CommitPendingEdits() {
    BlurAllStringEdits(true);
}

void PluginPanelView::OnWindowDeactivated() {
    hoverId_ = ControlId::None;
    hoverIndex_ = -1;
    pressedId_ = ControlId::None;
    pressedIndex_ = -1;
    pendingDrag_ = false;
    draggingSliderSettingIndex_ = -1;
    BlurAllStringEdits(true);
    ClosePluginSwitcher();
    CloseDropdown();
    CloseContextMenu();
    HideTooltip();
    RequestRender();
}

void PluginPanelView::RequestRender() const {
    if (requestRender_) requestRender_();
}

void PluginPanelView::NotifyLayoutChanged() const {
    if (onLayoutChanged_) onLayoutChanged_();
}

} // namespace PluginPanelUI
