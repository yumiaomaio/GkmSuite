/**
 * @file host.cpp
 * @brief Native Direct2D (WARP layered) overlay host for the OutGame footer tuning panel (F6).
 *
 * Key Mechanisms:
 * - Shared D2D Runtime: Runs FooterView on D2dUI::OverlayRuntime's shared high-priority UI thread,
 *   synchronizing foreground Z-order, DPI reanchoring, and accent theme globally.
 * - Live Config Bridge: Applies slider/stepper changes immediately to `Config::footer` and triggers
 *   `HookEngine::NotifyConfigChanged()`, with explicit disk save and reset-to-defaults actions.
 */

#include "view/footer/host.hpp"
#include "view/common/overlay_runtime.hpp"
#include "view/common/overlay_window.hpp"
#include "view/footer/types.hpp"
#include "view/footer/view.hpp"

#include "core/config/main.hpp"
#include "core/hook_engine.hpp"
#include "core/hook_registry.hpp"
#include "core/util/lang.hpp"
#include "core/util/log.hpp"
#include "core/util/platform.hpp"

#include <windows.h>

#include <atomic>
#include <memory>

namespace FooterHost {
namespace {

constexpr bool kLog = true;
constexpr ULONGLONG kToggleDebounceMs = 200;

std::atomic<bool> initialized{false};
std::atomic<ULONGLONG> lastToggleTick{0};

// UI-thread-only overlay window, view, and mirrored snapshots
Config::FooterData uiDataSnapshot{};
Config::FooterData savedSnapshot{};
std::unique_ptr<D2dUI::DCompHudWindow> panelWindow;
std::unique_ptr<FooterUI::FooterView> panelView;
bool lifecycleHooksRegistered = false;

FooterUI::FooterState BuildFooterState() {
    FooterUI::FooterState st{};
    st.data = FooterUI::ClampFooterData(uiDataSnapshot);
    st.saved = FooterUI::ClampFooterData(savedSnapshot);
    st.theme = D2dUI::OverlayRuntime::GetAccentTheme();
    st.locale = Lang::IsChinese() ? FooterUI::Locale::Zh : FooterUI::Locale::En;
    return st;
}

void SyncHitRectsOnUIThread() {
    if (!panelWindow || !panelView) return;
    std::vector<D2D1_RECT_F> rects;
    panelView->CollectHitRects(rects);
    panelWindow->SetHitRectsDip(rects);
}

void PushCurrentStateOnUIThread() {
    if (!panelView) return;
    panelView->SetState(BuildFooterState());
}

FooterUI::FooterCallbacks MakeCallbacks() {
    FooterUI::FooterCallbacks cb{};
    cb.onChange = [](const Config::FooterData& rawNext) {
        const Config::FooterData next = FooterUI::ClampFooterData(rawNext);
        uiDataSnapshot = next;
        D2dUI::OverlayRuntime::PostMainThreadTask([next]() {
            const Config::FooterData before = Config::footer;
            if (before.enabled != next.enabled || before.gather != next.gather || before.scale != next.scale ||
                before.gap != next.gap || before.y != next.y || before.leftX != next.leftX ||
                before.leftY != next.leftY || before.leftScale != next.leftScale ||
                before.rightX != next.rightX || before.rightY != next.rightY || before.rightScale != next.rightScale) {
                log_write<kLog>(
                    L"[footer_d2d] layout pushed: gather {:.2f}->{:.2f}, scale {:.2f}->{:.2f}, gap {:.2f}->{:.2f}, y {:.2f}->{:.2f}\n",
                    before.gather, next.gather, before.scale, next.scale, before.gap, next.gap, before.y, next.y);
            }
            Config::footer = next;
            HookEngine::NotifyConfigChanged();
        });
    };
    cb.onSave = []() {
        D2dUI::OverlayRuntime::PostMainThreadTask([]() {
            Config::footer.Save();
            const Config::FooterData saved = Config::footer;
            D2dUI::OverlayRuntime::PostTask([saved]() {
                savedSnapshot = saved;
            });
        });
    };
    cb.onResetAll = []() {
        D2dUI::OverlayRuntime::PostMainThreadTask([]() {
            Config::footer.Reset();
            const Config::FooterData def = Config::footer;
            HookEngine::NotifyConfigChanged();
            D2dUI::OverlayRuntime::PostTask([def]() {
                uiDataSnapshot = def;
                savedSnapshot = def;
                PushCurrentStateOnUIThread();
            });
        });
    };
    cb.onClose = []() {
        if (panelWindow) panelWindow->Hide();
    };
    cb.onDragStart = []() {
        if (panelWindow) panelWindow->StartDrag();
    };
    cb.onInputFocus = [](bool active) {
        if (panelWindow) panelWindow->SetTemporaryActivatable(active);
    };
    return cb;
}

void EnsureWindowCreatedOnUIThread() {
    if (!lifecycleHooksRegistered) {
        lifecycleHooksRegistered = true;
        D2dUI::OverlayRuntime::AddUIShutdownHook([] {
            if (panelWindow) {
                D2dUI::OverlayRuntime::UntrackWindow(panelWindow.get());
                panelView.reset();
                panelWindow->Destroy();
                panelWindow.reset();
            } else {
                panelView.reset();
            }
        });
        D2dUI::OverlayRuntime::AddProcessTerminateHook([] {
            panelView.release();
            panelWindow.release();
        });
        D2dUI::OverlayRuntime::SubscribeThemeChanged([](FooterUI::AccentTheme) {
            D2dUI::OverlayRuntime::PostTask([] {
                PushCurrentStateOnUIThread();
            });
        });
    }

    if (panelWindow && panelView) return;

    HWND gameHwnd = GetHWnd();
    if (!gameHwnd || !IsWindow(gameHwnd)) {
        log_write<kLog>(L"[footer_d2d] Game HWND unavailable\n");
        return;
    }

    panelWindow = std::make_unique<D2dUI::DCompHudWindow>();
    if (!panelWindow->Create(
            gameHwnd,
            L"GkmD2dFooterOverlay",
            L"GkmHook Footer Tuning Panel",
            static_cast<int>(FooterUI::FooterView::kCanvasWidth),
            static_cast<int>(FooterUI::FooterView::kCanvasHeight),
            0,
            true)) {
        log_write<kLog>(L"[footer_d2d] Failed to create Footer D2D window\n");
        panelWindow.reset();
        return;
    }

    panelWindow->SetAnchor(D2dUI::AnchorMode::Center, 0, 0);
    D2dUI::OverlayRuntime::TrackWindow(panelWindow.get());

    panelView = std::make_unique<FooterUI::FooterView>(panelWindow->Factory(), panelWindow->DWrite());
    panelView->SetCallbacks(MakeCallbacks());
    panelView->SetRequestRenderCallback([]() {
        if (panelWindow) panelWindow->RequestRender();
    });
    panelView->SetLayoutChangedCallback([]() {
        SyncHitRectsOnUIThread();
    });

    panelWindow->SetRenderCallback([](ID2D1DeviceContext* dc, D2D1_SIZE_F sizeDip) {
        return panelView ? panelView->Render(dc, sizeDip) : false;
    });
    panelWindow->SetInputCallback([](HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, D2D1_POINT_2F ptDip) {
        return panelView ? panelView->HandleInput(hwnd, msg, wParam, lParam, ptDip) : false;
    });
    panelWindow->SetCursorCallback([](D2D1_POINT_2F ptDip) {
        return panelView ? panelView->QueryCursor(ptDip) : nullptr;
    });
    panelWindow->SetDeactivatedCallback([]() {
        if (panelView) panelView->OnWindowDeactivated();
    });

    PushCurrentStateOnUIThread();
    SyncHitRectsOnUIThread();
}

bool EnsureHostReady() {
    if (!D2dUI::OverlayRuntime::EnsureStarted()) return false;
    initialized.store(true, std::memory_order_release);
    return true;
}

AutoInit _initFooterD2dHost{[] {
    HookEngine::KeyDown.subscribe([](const KeyEvent& e) {
        if (e.isRepeat || !Config::enabled) return;
        if (e.key == VK_F6 && !e.ctrl && !e.shift && !e.alt) {
            Toggle();
        }
    });
}};

} // namespace

void Initialize() {
    if (!EnsureHostReady()) return;
    const Config::FooterData snap = Config::footer;
    D2dUI::OverlayRuntime::PostTask([snap] {
        uiDataSnapshot = snap;
        savedSnapshot = snap;
        EnsureWindowCreatedOnUIThread();
    });
}

void Toggle() {
    const ULONGLONG now = GetTickCount64();
    const ULONGLONG prev = lastToggleTick.load(std::memory_order_relaxed);
    if (now - prev < kToggleDebounceMs) return;
    lastToggleTick.store(now, std::memory_order_relaxed);

    if (!EnsureHostReady()) return;
    const Config::FooterData snap = Config::footer;
    D2dUI::OverlayRuntime::PostTask([snap] {
        uiDataSnapshot = snap;
        if (!panelWindow) {
            savedSnapshot = snap;
        }
        EnsureWindowCreatedOnUIThread();
        if (!panelWindow) return;
        if (panelWindow->IsVisible()) {
            panelWindow->Hide();
        } else {
            PushCurrentStateOnUIThread();
            SyncHitRectsOnUIThread();
            panelWindow->Show();
        }
    });
}

void UpdateConfig() {
    if (!initialized.load(std::memory_order_acquire)) return;
    const Config::FooterData snap = Config::footer;
    D2dUI::OverlayRuntime::PostTask([snap] {
        uiDataSnapshot = snap;
        savedSnapshot = snap;
        PushCurrentStateOnUIThread();
    });
}

} // namespace FooterHost
