/**
 * @file host.cpp
 * @brief Native Direct2D overlay host for the Live playback floating bar (F7).
 *
 * Key Mechanisms:
 * - Shared D2D Runtime: Runs LiveBarView on D2dUI::OverlayRuntime's shared high-priority UI
 *   thread, handling animation waitable timers, DPI reanchoring, Z-order sync, and 10Hz polling.
 * - Coalesced State Push: Buffers the newest playback snapshot under a mutex with at most one
 *   pending UI-thread task so game-thread updates never stall.
 * - Recording Exclusion: Suspends cleanly while Live Recorder owns the screen and restores
 *   visibility afterwards.
 */

#include "view/live_bar/host.hpp"
#include "view/common/overlay_runtime.hpp"
#include "view/common/overlay_window.hpp"
#include "view/live_bar/types.hpp"
#include "view/live_bar/view.hpp"

#include "core/config/main.hpp"
#include "core/hook_registry.hpp"
#include "core/util/lang.hpp"
#include "core/util/log.hpp"
#include "core/util/platform.hpp"
#include "features/live/playback.hpp"
#include "features/live/sweat.hpp"
#include "render/coordinator.hpp"
#include "render/live_photo.hpp"
#include "render/vlsrp.hpp"
#include "state/lifecycle_state.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>
#include <mutex>

namespace LiveBarHost {
namespace {

constexpr bool kLog = true;
constexpr ULONGLONG kToggleDebounceMs = 200;
constexpr UINT kPollIntervalMs = 100;
constexpr UINT_PTR kPollTimerId = 1001;

std::atomic<bool> started{false};
std::mutex stateMutex;
State latestKnownState{};
State pendingState{};
bool hasReceivedTitle = false;

std::atomic<bool> stateScheduled{false};
std::atomic<bool> isBarOpen{false};
std::atomic<bool> suspendedForRecording{false};
std::atomic<ULONGLONG> lastToggleTick{0};
bool barWasOpenBeforeRecording = false;

// UI-thread-only overlay state
std::unique_ptr<D2dUI::DCompHudWindow> hudWindow;
std::unique_ptr<LiveBarUI::LiveBarView> barView;
bool pollTimerActive = false;
bool lifecycleHooksRegistered = false;

double SanitizeDouble(double value) {
    return std::isfinite(value) ? value : 0.0;
}

float SanitizeFloat(float value, float fallback) {
    return std::isfinite(value) ? value : fallback;
}

State BuildSeedState() {
    State seed{};
    const auto photoOpts = Render::LivePhoto::GetOptions();
    seed.viewportMode = Config::LiveExpandMode;
    seed.nativeAspect = Render::VLSRP::GetLiveNativeAspect();
    seed.sweatLevel = Live::Sweat::GetMode();
    seed.photoRatio = Render::LivePhoto::GetEffectiveRatio();
    seed.photoFitMode = photoOpts.fitMode;
    seed.photoMaxRes = photoOpts.maxResolution;
    seed.style = Config::LiveHudStyle;
    seed.supersample = static_cast<float>(Config::liveSupersampleRatio);
    seed.seekStep = Live::Playback::GetSkipSeconds();
    seed.duration = 180.0;
    return seed;
}

LiveBarUI::ViewState ToViewState(const State& s) {
    LiveBarUI::ViewState v{};
    v.playing = s.playing;
    v.ended = s.ended;
    v.recording = s.recording;
    v.viewportMode = s.viewportMode;
    v.nativeAspect = SanitizeFloat(s.nativeAspect, 2.35f);
    v.sweatLevel = s.sweatLevel;
    v.photoRatio = (s.photoRatio >= 1 && s.photoRatio <= 3) ? s.photoRatio : 1;
    v.photoFitMode = s.photoFitMode <= 0 ? 0 : 1;
    v.photoMaxRes = LiveBarUI::MapPhotoResolution(s.photoMaxRes);
    v.style = s.style;
    v.theme = D2dUI::OverlayRuntime::GetAccentTheme();
    v.locale = Lang::IsChinese() ? LiveBarUI::Locale::Zh : LiveBarUI::Locale::En;
    v.sourceWidth = s.sourceWidth;
    v.sourceHeight = s.sourceHeight;
    v.supersample = std::clamp(SanitizeFloat(s.supersample, 1.0f), 1.0f, 16.0f);
    v.seekStep = std::clamp(SanitizeFloat(s.seekStep, 10.0f), 0.01f, 99.0f);
    v.playbackRate = std::max(0.25f, SanitizeFloat(s.playbackRate, 1.0f));
    v.duration = std::max(0.0, SanitizeDouble(s.duration));
    v.currentTime = std::clamp(SanitizeDouble(s.currentTime), 0.0, v.duration);
    v.musicTitle = s.musicTitle;
    v.musicArtist = s.musicArtist;
    v.hasReceivedTitle = hasReceivedTitle || !s.musicTitle.empty();
    return v;
}

void SyncHitRectsOnUIThread() {
    if (!hudWindow || !barView) return;
    std::vector<D2D1_RECT_F> hitRects;
    barView->CollectHitRects(hitRects);
    hudWindow->SetHitRectsDip(hitRects);
}

void UpdatePollTimerOnUIThread() {
    const bool shouldPoll = hudWindow && hudWindow->IsVisible();
    if (shouldPoll && !pollTimerActive) {
        pollTimerActive = true;
        D2dUI::OverlayRuntime::StartTimer(kPollTimerId, kPollIntervalMs, [] {
            if (hudWindow && hudWindow->IsVisible()) {
                Live::Playback::RequestStatePoll();
            } else {
                UpdatePollTimerOnUIThread();
            }
        });
        Live::Playback::RequestStatePoll();
    } else if (!shouldPoll && pollTimerActive) {
        pollTimerActive = false;
        D2dUI::OverlayRuntime::StopTimer(kPollTimerId);
    }
}

void SyncOpenFlagOnUIThread() {
    isBarOpen.store(hudWindow && hudWindow->IsVisible(), std::memory_order_release);
    UpdatePollTimerOnUIThread();
}

void PushCachedStateOnUIThread() {
    if (!barView) return;
    State copy{};
    {
        std::scoped_lock lock(stateMutex);
        copy = latestKnownState;
        if (!copy.musicTitle.empty()) {
            hasReceivedTitle = true;
        }
    }
    barView->SetState(ToViewState(copy));
}

void EnsureWindowCreatedOnUIThread() {
    if (!lifecycleHooksRegistered) {
        lifecycleHooksRegistered = true;
        D2dUI::OverlayRuntime::AddUIShutdownHook([] {
            isBarOpen.store(false, std::memory_order_release);
            if (pollTimerActive) {
                pollTimerActive = false;
                D2dUI::OverlayRuntime::StopTimer(kPollTimerId);
            }
            if (hudWindow) {
                D2dUI::OverlayRuntime::UntrackWindow(hudWindow.get());
                barView.reset();
                hudWindow->Destroy();
                hudWindow.reset();
            } else {
                barView.reset();
            }
        });
        D2dUI::OverlayRuntime::AddProcessTerminateHook([] {
            isBarOpen.store(false, std::memory_order_release);
            barView.release();
            hudWindow.release();
        });
        D2dUI::OverlayRuntime::SubscribeThemeChanged([](LiveBarUI::AccentTheme) {
            D2dUI::OverlayRuntime::PostTask([] {
                PushCachedStateOnUIThread();
            });
        });
    }

    if (hudWindow && barView) return;

    HWND gameHwnd = GetHWnd();
    if (!gameHwnd || !IsWindow(gameHwnd)) {
        log_write<kLog>(L"[live_bar_d2d] Game HWND unavailable\n");
        return;
    }

    hudWindow = std::make_unique<D2dUI::DCompHudWindow>();
    if (!hudWindow->Create(
            gameHwnd,
            L"GkmD2dLiveBarOverlay",
            L"GkmHook Live HUD",
            static_cast<int>(LiveBarUI::LiveBarView::kCanvasRootWidth),
            static_cast<int>(LiveBarUI::LiveBarView::kCanvasRootHeight),
            -static_cast<int>(LiveBarUI::LiveBarView::kWindowBottomOffsetDip))) {
        log_write<kLog>(L"[live_bar_d2d] Failed to create DCompHudWindow\n");
        hudWindow.reset();
        return;
    }

    D2dUI::OverlayRuntime::TrackWindow(hudWindow.get());
    barView = std::make_unique<LiveBarUI::LiveBarView>(hudWindow->Factory(), hudWindow->DWrite());

    LiveBarUI::Callbacks cb{};
    cb.onPlayPause = [](bool playing) {
        Live::Playback::PostCommand(playing ? Live::Playback::Command::Play : Live::Playback::Command::Pause);
    };
    cb.onSeek = [](double seconds) {
        Live::Playback::PostCommand(Live::Playback::Command::Seek, seconds);
    };
    cb.onSkipBy = [](double delta) {
        Live::Playback::PostCommand(
            delta < 0.0 ? Live::Playback::Command::Backward : Live::Playback::Command::Forward);
    };
    cb.onSetSeekStep = [](float seconds) {
        {
            std::scoped_lock lock(stateMutex);
            latestKnownState.seekStep = seconds;
        }
        D2dUI::OverlayRuntime::PostMainThreadTask([seconds]() {
            Live::Playback::SetSkipSeconds(seconds);
        });
    };
    cb.onSetViewportMode = [](LiveBarUI::LiveExpandMode mode) {
        {
            std::scoped_lock lock(stateMutex);
            latestKnownState.viewportMode = mode;
        }
        Live::Playback::PostCommand(Live::Playback::Command::SetExpandMode, static_cast<double>(mode));
    };
    cb.onSetSweatLevel = [](LiveBarUI::LiveSweatRemove level) {
        {
            std::scoped_lock lock(stateMutex);
            latestKnownState.sweatLevel = level;
        }
        Live::Playback::PostCommand(Live::Playback::Command::SetSweat, static_cast<double>(level));
    };
    cb.onSetSupersample = [](float ratio) {
        {
            std::scoped_lock lock(stateMutex);
            latestKnownState.supersample = ratio;
        }
        Live::Playback::PostCommand(Live::Playback::Command::SetSupersample, static_cast<double>(ratio));
    };
    cb.onSetPhotoConfig = [](int ratio, int fitMode, int maxRes) {
        {
            std::scoped_lock lock(stateMutex);
            latestKnownState.photoRatio = ratio;
            latestKnownState.photoFitMode = fitMode;
            latestKnownState.photoMaxRes = maxRes;
        }
        Live::Playback::PostCommand(
            Live::Playback::Command::SetPhotoConfig,
            static_cast<double>(maxRes),
            ratio,
            fitMode);
    };
    cb.onSetStyle = [](LiveBarUI::LiveHudStyle style) {
        {
            std::scoped_lock lock(stateMutex);
            latestKnownState.style = style;
        }
        D2dUI::OverlayRuntime::PostMainThreadTask([style]() {
            Config::LiveHudStyle = style;
            Config::SaveConfig();
        });
    };
    cb.onClose = []() {
        if (hudWindow) hudWindow->Hide();
        SyncOpenFlagOnUIThread();
    };
    cb.onDragStart = []() {
        if (hudWindow) hudWindow->StartDrag();
    };
    cb.onReanchor = []() {
        if (hudWindow) hudWindow->Reanchor(true);
    };
    cb.onInputFocus = [](bool active) {
        if (hudWindow) hudWindow->SetTemporaryActivatable(active);
    };

    barView->SetCallbacks(std::move(cb));
    barView->SetRequestRenderCallback([]() {
        if (hudWindow) hudWindow->RequestRender();
    });
    barView->SetLayoutChangedCallback([]() {
        SyncHitRectsOnUIThread();
    });

    hudWindow->SetRenderCallback([](ID2D1DeviceContext* dc, D2D1_SIZE_F sizeDip) {
        return barView ? barView->Render(dc, sizeDip) : false;
    });
    hudWindow->SetInputCallback([](HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, D2D1_POINT_2F ptDip) {
        return barView ? barView->HandleInput(hwnd, msg, wParam, lParam, ptDip) : false;
    });
    hudWindow->SetDeactivatedCallback([]() {
        if (barView) barView->OnWindowDeactivated();
    });
    hudWindow->SetClosedCallback([]() {
        SyncOpenFlagOnUIThread();
    });

    PushCachedStateOnUIThread();
    SyncHitRectsOnUIThread();
}

bool EnsureHostReady() {
    if (!D2dUI::OverlayRuntime::EnsureStarted()) return false;
    if (!started.exchange(true, std::memory_order_acq_rel)) {
        std::scoped_lock sLock(stateMutex);
        latestKnownState = BuildSeedState();
        pendingState = latestKnownState;
    }
    return true;
}

void SuspendForRecording() {
    if (suspendedForRecording.exchange(true, std::memory_order_acq_rel)) return;
    barWasOpenBeforeRecording = isBarOpen.load(std::memory_order_acquire);
    if (barWasOpenBeforeRecording) {
        Close();
    }
}

void ResumeAfterRecording() {
    if (!suspendedForRecording.exchange(false, std::memory_order_acq_rel)) return;
    if (barWasOpenBeforeRecording) {
        Open();
    }
    barWasOpenBeforeRecording = false;
}

AutoInit _initLiveD2dHost{[] {
    LifecycleState::RecordingChanged.subscribe([](bool recording) {
        if (recording) {
            SuspendForRecording();
        } else {
            ResumeAfterRecording();
        }
    });
}};

} // namespace

void Open() {
    if (suspendedForRecording.load(std::memory_order_acquire)) return;
    if (!EnsureHostReady()) return;

    isBarOpen.store(true, std::memory_order_release);
    D2dUI::OverlayRuntime::PostTask([] {
        if (suspendedForRecording.load(std::memory_order_acquire)) {
            SyncOpenFlagOnUIThread();
            return;
        }
        EnsureWindowCreatedOnUIThread();
        if (hudWindow) {
            PushCachedStateOnUIThread();
            SyncHitRectsOnUIThread();
            hudWindow->Show();
        }
        SyncOpenFlagOnUIThread();
    });
}

void Close() {
    isBarOpen.store(false, std::memory_order_release);
    if (!started.load(std::memory_order_acquire)) return;

    D2dUI::OverlayRuntime::PostTask([] {
        if (hudWindow) {
            hudWindow->Hide();
        }
        SyncOpenFlagOnUIThread();
    });
}

void Toggle() {
    if (suspendedForRecording.load(std::memory_order_acquire)) return;

    const ULONGLONG now = GetTickCount64();
    const ULONGLONG prev = lastToggleTick.load(std::memory_order_relaxed);
    if (now - prev < kToggleDebounceMs) return;
    lastToggleTick.store(now, std::memory_order_relaxed);

    if (!EnsureHostReady()) return;
    D2dUI::OverlayRuntime::PostTask([] {
        if (suspendedForRecording.load(std::memory_order_acquire)) {
            SyncOpenFlagOnUIThread();
            return;
        }
        EnsureWindowCreatedOnUIThread();
        if (hudWindow) {
            if (hudWindow->IsVisible()) {
                hudWindow->Hide();
            } else {
                PushCachedStateOnUIThread();
                SyncHitRectsOnUIThread();
                hudWindow->Show();
            }
        }
        SyncOpenFlagOnUIThread();
    });
}

bool IsOpen() {
    return hudWindow && hudWindow->IsVisible();
}

float BottomBandDip() {
    return barView ? barView->BottomBandDip() : 0.0f;
}

void Shutdown() {
    Close();
}

void PushState(const State& state) {
    if (!started.load(std::memory_order_acquire)) return;

    {
        std::scoped_lock lock(stateMutex);
        latestKnownState = state;
        pendingState = state;
    }

    if (!isBarOpen.load(std::memory_order_acquire)) return;
    if (stateScheduled.exchange(true, std::memory_order_acq_rel)) return;

    D2dUI::OverlayRuntime::PostTask([] {
        stateScheduled.store(false, std::memory_order_release);
        if (hudWindow && hudWindow->IsVisible() && barView) {
            State copy{};
            {
                std::scoped_lock lock(stateMutex);
                copy = pendingState;
                if (!copy.musicTitle.empty()) {
                    hasReceivedTitle = true;
                }
            }
            barView->SetState(ToViewState(copy));
        }
    });
}

} // namespace LiveBarHost
