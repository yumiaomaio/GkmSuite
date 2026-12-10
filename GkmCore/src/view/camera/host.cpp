/**
 * @file host.cpp
 * @brief Native Direct2D (WARP layered) overlay host for the 3D Photography HUD and Controls.
 *
 * Key Mechanisms:
 * - Shared D2D Runtime: Runs the bottom-center telemetry HUD (no-activate) and right-center
 *   flight controls windows on D2dUI::OverlayRuntime's shared high-priority UI thread.
 * - Coalesced Telemetry Streaming: Buffers the newest snapshot under a mutex with at most one
 *   pending UI-thread task so 60Hz camera updates never back up the dispatcher.
 * - Global Theme & Sync: Mirrors speed scales, noclip state, and shared accent theme across
 *   both camera views and other D2D panels, dispatching edits to the active camera backend.
 */

#include "view/camera/host.hpp"
#include "view/camera/controls_view.hpp"
#include "view/camera/hud_view.hpp"
#include "view/camera/types.hpp"
#include "view/common/overlay_runtime.hpp"
#include "view/common/overlay_window.hpp"
#include "view/live_bar/host.hpp"

#include "core/hook_engine.hpp"
#include "core/hook_registry.hpp"
#include "core/util/lang.hpp"
#include "core/util/log.hpp"
#include "core/util/platform.hpp"

#include <windows.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace CameraHost {
namespace {

constexpr bool kLog = true;
constexpr ULONGLONG kToggleDebounceMs = 200;
constexpr int kHudBaseBottomDip = 28;
constexpr int kHudBarGapDip = 8;

std::atomic<bool> initialized{false};
std::atomic<bool> telemetryScheduled{false};
std::atomic<bool> anyPanelVisible{false};
std::atomic<ULONGLONG> lastToggleTick{0};

std::mutex telemetryMutex;
TelemetrySnapshot pendingTelemetry{};
TelemetrySnapshot latestKnownTelemetry{};

struct RegisteredBackend {
    std::string name;
    BackendCallbacks callbacks;
};

std::mutex backendMutex;
std::vector<RegisteredBackend> backends;
std::string activeBackendName;
std::string defaultBackendName;

BackendCallbacks GetActiveBackendCallbacks() {
    std::scoped_lock lock(backendMutex);
    const std::string& target = !activeBackendName.empty() ? activeBackendName : defaultBackendName;
    if (!target.empty()) {
        for (const auto& entry : backends) {
            if (entry.name == target) return entry.callbacks;
        }
    }
    if (!backends.empty()) return backends.front().callbacks;
    return {};
}

// UI-thread-only overlay windows and views
std::unique_ptr<D2dUI::DCompHudWindow> hudWindow;
std::unique_ptr<D2dUI::DCompHudWindow> controlsWindow;
std::unique_ptr<CameraUI::CameraHudView> hudView;
std::unique_ptr<CameraUI::CameraControlsView> controlsView;
bool lifecycleHooksRegistered = false;

CameraUI::CameraState BuildCameraState(const TelemetrySnapshot& snap) {
    CameraUI::CameraState st{};
    st.telemetry = snap;
    st.horizontalScale = CameraUI::RoundAxisScale(0, snap.horizontalScale > 0.0f ? snap.horizontalScale : 1.0f);
    st.verticalScale = CameraUI::RoundAxisScale(1, snap.verticalScale > 0.0f ? snap.verticalScale : 1.0f);
    st.rotationScale = CameraUI::RoundAxisScale(2, snap.rotationScale > 0.0f ? snap.rotationScale : 1.0f);
    st.tiltScale = CameraUI::RoundAxisScale(3, snap.tiltScale > 0.0f ? snap.tiltScale : 1.0f);
    st.noclipEnabled = snap.noclipEnabled;
    st.theme = D2dUI::OverlayRuntime::GetAccentTheme();
    st.locale = Lang::IsChinese() ? CameraUI::Locale::Zh : CameraUI::Locale::En;
    return st;
}

void SyncVisibleFlagOnUIThread() {
    const bool visible =
        (hudWindow && hudWindow->IsVisible()) ||
        (controlsWindow && controlsWindow->IsVisible());
    anyPanelVisible.store(visible, std::memory_order_release);
}

void SyncHudHitRectsOnUIThread() {
    if (!hudWindow || !hudView) return;
    std::vector<D2D1_RECT_F> rects;
    hudView->CollectHitRects(rects);
    hudWindow->SetHitRectsDip(rects);
}

void SyncControlsHitRectsOnUIThread() {
    if (!controlsWindow || !controlsView) return;
    std::vector<D2D1_RECT_F> rects;
    controlsView->CollectHitRects(rects);
    controlsWindow->SetHitRectsDip(rects);
}

int HudBottomOffsetDip() {
    if (!LiveBarHost::IsOpen()) return kHudBaseBottomDip;
    return static_cast<int>(LiveBarHost::BottomBandDip() + 0.5f) + kHudBarGapDip;
}

int hudAnchorBandDip = -1;

void SyncHudBottomAnchorOnUIThread() {
    if (!hudWindow) return;

    const int band = LiveBarHost::IsOpen()
        ? static_cast<int>(LiveBarHost::BottomBandDip() + 0.5f)
        : -1;
    if (band == hudAnchorBandDip) return;

    hudAnchorBandDip = band;
    hudWindow->Reanchor(false);
}

void PushCachedStateOnUIThread(bool toHud, bool toControls) {
    TelemetrySnapshot copy{};
    {
        std::scoped_lock lock(telemetryMutex);
        copy = latestKnownTelemetry;
    }
    const CameraUI::CameraState state = BuildCameraState(copy);
    if (toHud && hudView) {
        hudView->SetState(state);
    }
    if (toControls && controlsView) {
        controlsView->SetState(state);
    }
}

CameraUI::CameraCallbacks MakeSharedCallbacks(bool isHud) {
    CameraUI::CameraCallbacks cb{};
    cb.onCommand = [](const ControlCommand& cmd) {
        TelemetrySnapshot copy{};
        {
            std::scoped_lock lock(telemetryMutex);
            latestKnownTelemetry.masterSpeed = cmd.masterSpeed;
            latestKnownTelemetry.horizontalScale = cmd.horizontalScale;
            latestKnownTelemetry.verticalScale = cmd.verticalScale;
            latestKnownTelemetry.rotationScale = cmd.rotationScale;
            latestKnownTelemetry.tiltScale = cmd.tiltScale;
            latestKnownTelemetry.noclipEnabled = cmd.noclipEnabled;
            pendingTelemetry = latestKnownTelemetry;
            copy = latestKnownTelemetry;
        }
        D2dUI::OverlayRuntime::PostMainThreadTask([cmd]() {
            auto backend = GetActiveBackendCallbacks();
            if (backend.applyCommand) backend.applyCommand(cmd);
        });
        const CameraUI::CameraState state = BuildCameraState(copy);
        if (hudView && hudWindow && hudWindow->IsVisible()) {
            hudView->SetState(state);
        }
        if (controlsView && controlsWindow && controlsWindow->IsVisible()) {
            controlsView->SetState(state);
        }
    };
    cb.onSave = []() {
        D2dUI::OverlayRuntime::PostMainThreadTask([]() {
            auto backend = GetActiveBackendCallbacks();
            if (backend.saveSpeedConfig) backend.saveSpeedConfig();
        });
    };
    cb.onResetAll = []() {
        D2dUI::OverlayRuntime::PostMainThreadTask([]() {
            auto backend = GetActiveBackendCallbacks();
            if (backend.resetSpeedConfig) backend.resetSpeedConfig();
            ControlCommand defaultCmd{};
            if (backend.applyCommand) backend.applyCommand(defaultCmd);
        });
        TelemetrySnapshot copy{};
        {
            std::scoped_lock lock(telemetryMutex);
            latestKnownTelemetry.masterSpeed = 1.0f;
            latestKnownTelemetry.horizontalScale = 1.0f;
            latestKnownTelemetry.verticalScale = 1.0f;
            latestKnownTelemetry.rotationScale = 1.0f;
            latestKnownTelemetry.tiltScale = 1.0f;
            latestKnownTelemetry.noclipEnabled = false;
            pendingTelemetry = latestKnownTelemetry;
            copy = latestKnownTelemetry;
        }
        const CameraUI::CameraState state = BuildCameraState(copy);
        if (hudView && hudWindow && hudWindow->IsVisible()) {
            hudView->SetState(state);
        }
        if (controlsView && controlsWindow && controlsWindow->IsVisible()) {
            controlsView->SetState(state);
        }
    };
    cb.onOpenControls = []() {
        if (!controlsWindow) return;
        PushCachedStateOnUIThread(false, true);
        SyncControlsHitRectsOnUIThread();
        if (controlsView && !controlsWindow->IsVisible()) controlsView->TriggerEntrance();
        controlsWindow->Show();
        SyncVisibleFlagOnUIThread();
    };
    cb.onOpenHud = []() {
        if (!hudWindow) return;
        SyncHudBottomAnchorOnUIThread();
        PushCachedStateOnUIThread(true, false);
        SyncHudHitRectsOnUIThread();
        if (hudView && !hudWindow->IsVisible()) hudView->TriggerEntrance();
        hudWindow->Show();
        SyncVisibleFlagOnUIThread();
    };
    cb.onClose = [isHud]() {
        if (isHud) {
            if (hudWindow) hudWindow->Hide();
        } else {
            if (controlsWindow) controlsWindow->Hide();
        }
        SyncVisibleFlagOnUIThread();
    };
    cb.onDragStart = [isHud]() {
        if (isHud) {
            if (hudWindow) hudWindow->StartDrag();
        } else {
            if (controlsWindow) controlsWindow->StartDrag();
        }
    };
    cb.onInputFocus = [isHud](bool active) {
        if (!isHud && controlsWindow) controlsWindow->SetTemporaryActivatable(active);
    };
    return cb;
}

void EnsureWindowsCreatedOnUIThread() {
    if (!lifecycleHooksRegistered) {
        lifecycleHooksRegistered = true;
        D2dUI::OverlayRuntime::AddUIShutdownHook([] {
            anyPanelVisible.store(false, std::memory_order_release);
            if (hudWindow) {
                D2dUI::OverlayRuntime::UntrackWindow(hudWindow.get());
            }
            if (controlsWindow) {
                D2dUI::OverlayRuntime::UntrackWindow(controlsWindow.get());
            }
            hudView.reset();
            controlsView.reset();
            if (hudWindow) {
                hudWindow->Destroy();
                hudWindow.reset();
            }
            if (controlsWindow) {
                controlsWindow->Destroy();
                controlsWindow.reset();
            }
        });
        D2dUI::OverlayRuntime::AddProcessTerminateHook([] {
            anyPanelVisible.store(false, std::memory_order_release);
            hudView.release();
            controlsView.release();
            hudWindow.release();
            controlsWindow.release();
        });
        D2dUI::OverlayRuntime::SubscribeThemeChanged([](CameraUI::AccentTheme) {
            D2dUI::OverlayRuntime::PostTask([] {
                PushCachedStateOnUIThread(true, true);
            });
        });
    }

    if (hudWindow && controlsWindow && hudView && controlsView) return;

    HWND gameHwnd = GetHWnd();
    if (!gameHwnd || !IsWindow(gameHwnd)) {
        log_write<kLog>(L"[camera_d2d] Game HWND unavailable\n");
        return;
    }

    if (!hudWindow) {
        hudWindow = std::make_unique<D2dUI::DCompHudWindow>();
        if (!hudWindow->Create(
                gameHwnd,
                L"GkmD2dCameraHudOverlay",
                L"GkmHook Camera Telemetry HUD",
                static_cast<int>(CameraUI::CameraHudView::kCanvasWidth),
                static_cast<int>(CameraUI::CameraHudView::kCanvasHeight),
                28,
                true)) {
            log_write<kLog>(L"[camera_d2d] Failed to create Camera HUD window\n");
            hudWindow.reset();
        } else {
            hudWindow->SetBottomOffsetProvider(&HudBottomOffsetDip);
            D2dUI::OverlayRuntime::TrackWindow(hudWindow.get());
            hudView = std::make_unique<CameraUI::CameraHudView>(hudWindow->Factory(), hudWindow->DWrite());
            hudView->SetCallbacks(MakeSharedCallbacks(true));
            hudView->SetRequestRenderCallback([]() {
                if (hudWindow) hudWindow->RequestRender();
            });
            hudView->SetLayoutChangedCallback([]() {
                SyncHudHitRectsOnUIThread();
            });
            hudWindow->SetRenderCallback([](ID2D1DeviceContext* dc, D2D1_SIZE_F sizeDip) {
                return hudView ? hudView->Render(dc, sizeDip) : false;
            });
            hudWindow->SetInputCallback([](HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, D2D1_POINT_2F ptDip) {
                return hudView ? hudView->HandleInput(hwnd, msg, wParam, lParam, ptDip) : false;
            });
            hudWindow->SetDeactivatedCallback([]() {
                if (hudView) hudView->OnWindowDeactivated();
            });
            hudWindow->SetClosedCallback([]() {
                SyncVisibleFlagOnUIThread();
            });
            PushCachedStateOnUIThread(true, false);
            SyncHudHitRectsOnUIThread();
        }
    }

    if (!controlsWindow) {
        controlsWindow = std::make_unique<D2dUI::DCompHudWindow>();
        if (!controlsWindow->Create(
                gameHwnd,
                L"GkmD2dCameraControlsOverlay",
                L"GkmHook Camera Controls",
                static_cast<int>(CameraUI::CameraControlsView::kCanvasWidth),
                static_cast<int>(CameraUI::CameraControlsView::kCanvasHeight),
                0,
                true)) {
            log_write<kLog>(L"[camera_d2d] Failed to create Camera Controls window\n");
            controlsWindow.reset();
        } else {
            controlsWindow->SetAnchor(D2dUI::AnchorMode::RightCenter, 0, 10);
            D2dUI::OverlayRuntime::TrackWindow(controlsWindow.get());
            controlsView = std::make_unique<CameraUI::CameraControlsView>(controlsWindow->Factory(), controlsWindow->DWrite());
            controlsView->SetCallbacks(MakeSharedCallbacks(false));
            controlsView->SetRequestRenderCallback([]() {
                if (controlsWindow) controlsWindow->RequestRender();
            });
            controlsView->SetLayoutChangedCallback([]() {
                SyncControlsHitRectsOnUIThread();
            });
            controlsWindow->SetRenderCallback([](ID2D1DeviceContext* dc, D2D1_SIZE_F sizeDip) {
                return controlsView ? controlsView->Render(dc, sizeDip) : false;
            });
            controlsWindow->SetInputCallback([](HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, D2D1_POINT_2F ptDip) {
                return controlsView ? controlsView->HandleInput(hwnd, msg, wParam, lParam, ptDip) : false;
            });
            controlsWindow->SetCursorCallback([](D2D1_POINT_2F ptDip) {
                return controlsView ? controlsView->QueryCursor(ptDip) : nullptr;
            });
            controlsWindow->SetDeactivatedCallback([]() {
                if (controlsView) controlsView->OnWindowDeactivated();
            });
            controlsWindow->SetClosedCallback([]() {
                SyncVisibleFlagOnUIThread();
            });
            PushCachedStateOnUIThread(false, true);
            SyncControlsHitRectsOnUIThread();
        }
    }
}

bool EnsureHostReady() {
    if (!D2dUI::OverlayRuntime::EnsureStarted()) return false;
    if (!initialized.exchange(true, std::memory_order_acq_rel)) {
        std::scoped_lock tLock(telemetryMutex);
        auto backend = GetActiveBackendCallbacks();
        if (backend.populateInitialTelemetry) {
            backend.populateInitialTelemetry(latestKnownTelemetry);
        }
        pendingTelemetry = latestKnownTelemetry;
    }
    return true;
}

AutoInit _initCameraD2dHost{[] {
    HookEngine::KeyDown.subscribe([](const KeyEvent& e) {
        if (e.isRepeat) return;
        if (e.key == VK_F8 && !e.ctrl && !e.shift && !e.alt) {
            Toggle();
        }
    });
}};

} // namespace

void RegisterBackend(const char* name, const BackendCallbacks& callbacks, bool makeDefault) {
    if (!name || !*name) return;
    std::scoped_lock lock(backendMutex);
    for (auto& entry : backends) {
        if (entry.name == name) {
            entry.callbacks = callbacks;
            if (makeDefault || defaultBackendName.empty()) {
                defaultBackendName = name;
            }
            return;
        }
    }
    backends.push_back({name, callbacks});
    if (makeDefault || defaultBackendName.empty()) {
        defaultBackendName = name;
    }
}

void ActivateBackend(const char* name) {
    if (!name || !*name) return;
    BackendCallbacks cb{};
    {
        std::scoped_lock lock(backendMutex);
        activeBackendName = name;
        for (const auto& entry : backends) {
            if (entry.name == name) {
                cb = entry.callbacks;
                break;
            }
        }
    }
    if (cb.populateInitialTelemetry) {
        {
            std::scoped_lock tLock(telemetryMutex);
            cb.populateInitialTelemetry(latestKnownTelemetry);
            pendingTelemetry = latestKnownTelemetry;
        }
        if (anyPanelVisible.load(std::memory_order_acquire)) {
            D2dUI::OverlayRuntime::PostTask([] {
                PushCachedStateOnUIThread(true, true);
            });
        }
    }
}

void DeactivateBackend(const char* name) {
    if (!name || !*name) return;
    std::scoped_lock lock(backendMutex);
    if (activeBackendName == name) {
        activeBackendName.clear();
    }
}

void Initialize() {
    if (!EnsureHostReady()) return;
    D2dUI::OverlayRuntime::PostTask([] {
        EnsureWindowsCreatedOnUIThread();
    });
}

void Open() {
    if (!EnsureHostReady()) return;
    D2dUI::OverlayRuntime::PostTask([] {
        EnsureWindowsCreatedOnUIThread();
        if (hudWindow) {
            SyncHudBottomAnchorOnUIThread();
            PushCachedStateOnUIThread(true, false);
            SyncHudHitRectsOnUIThread();
            if (hudView && !hudWindow->IsVisible()) hudView->TriggerEntrance();
            hudWindow->Show();
        }
        SyncVisibleFlagOnUIThread();
    });
}

void Close() {
    if (!initialized.load(std::memory_order_acquire)) return;
    D2dUI::OverlayRuntime::PostTask([] {
        if (hudWindow) hudWindow->Hide();
        if (controlsWindow) controlsWindow->Hide();
        SyncVisibleFlagOnUIThread();
    });
}

void Toggle() {
    const ULONGLONG now = GetTickCount64();
    const ULONGLONG prev = lastToggleTick.load(std::memory_order_relaxed);
    if (now - prev < kToggleDebounceMs) return;
    lastToggleTick.store(now, std::memory_order_relaxed);

    if (!EnsureHostReady()) return;
    D2dUI::OverlayRuntime::PostTask([] {
        EnsureWindowsCreatedOnUIThread();
        const bool visible =
            (hudWindow && hudWindow->IsVisible()) ||
            (controlsWindow && controlsWindow->IsVisible());
        if (visible) {
            if (hudWindow) hudWindow->Hide();
            if (controlsWindow) controlsWindow->Hide();
        } else if (hudWindow) {
            SyncHudBottomAnchorOnUIThread();
            PushCachedStateOnUIThread(true, false);
            SyncHudHitRectsOnUIThread();
            if (hudView && !hudWindow->IsVisible()) hudView->TriggerEntrance();
            hudWindow->Show();
        }
        SyncVisibleFlagOnUIThread();
    });
}

void PushTelemetry(const TelemetrySnapshot& data) {
    if (!initialized.load(std::memory_order_acquire)) return;

    {
        std::scoped_lock lock(telemetryMutex);
        latestKnownTelemetry = data;
        pendingTelemetry = data;
    }

    if (!anyPanelVisible.load(std::memory_order_acquire)) return;
    if (telemetryScheduled.exchange(true, std::memory_order_acq_rel)) return;

    D2dUI::OverlayRuntime::PostTask([] {
        telemetryScheduled.store(false, std::memory_order_release);
        TelemetrySnapshot copy{};
        {
            std::scoped_lock lock(telemetryMutex);
            copy = pendingTelemetry;
        }
        const bool hudVis = hudWindow && hudWindow->IsVisible();
        const bool ctrlVis = controlsWindow && controlsWindow->IsVisible();
        if (!hudVis && !ctrlVis) return;
        if (hudVis) SyncHudBottomAnchorOnUIThread();

        const CameraUI::CameraState state = BuildCameraState(copy);
        if (hudVis && hudView) hudView->SetState(state);
        if (ctrlVis && controlsView) controlsView->SetState(state);
    });
}

bool IsActive() {
    return initialized.load(std::memory_order_acquire);
}

} // namespace CameraHost
