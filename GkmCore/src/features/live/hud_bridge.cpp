/**
 * @file hud_bridge.cpp
 * @brief Win32 command marshaling and LiveBar HUD telemetry aggregation bridge.
 *
 * Key Mechanisms:
 * - Thread-Safe Win32 Marshaling: Posts UI commands and poll requests via WM_APP + 24/25
 *   and registers a HookEngine message filter so all IL2CPP calls run on the main game thread.
 * - Cross-Subsystem State Aggregation: Combines timeline state, track metadata, viewport
 *   expansion, sweat level, photo configuration, and VLSRP resolution for LiveBarHost.
 */

#include "features/live/metadata.hpp"
#include "features/live/playback.hpp"
#include "features/live/sweat.hpp"
#include "core/config/main.hpp"
#include "core/hook_engine.hpp"
#include "core/hook_registry.hpp"
#include "core/util/log.hpp"
#include "core/util/platform.hpp"
#include "render/coordinator.hpp"
#include "render/live_photo.hpp"
#include "render/vlsrp.hpp"
#include "state/lifecycle_state.hpp"
#include "view/live_bar/host.hpp"

#include <cmath>

namespace Live::Playback {
namespace {

// ==================== Constants & Types ====================
struct CommandMessage {
    Command command;
    double value;
    int extra1;
    int extra2;
};

// ==================== Implementation & Slices ====================

// -------------------- State Publishing --------------------

LiveBarHost::State BuildBaseHudState() {
    const auto track = Metadata::GetCurrent(GetCurrentPresenter());
    int rtWidth = 0;
    int rtHeight = 0;
    Render::VLSRP::GetRenderTargetSize(rtWidth, rtHeight);

    const auto photoOpts = Render::LivePhoto::GetOptions();

    return {
        .playing = false,
        .ended = false,
        .recording = LifecycleState::IsRecordingOrPending(),
        .viewportMode = Config::LiveExpandMode,
        .nativeAspect = Render::VLSRP::GetLiveNativeAspect(),
        .sweatLevel = Sweat::GetMode(),
        .photoRatio = Render::LivePhoto::GetEffectiveRatio(),
        .photoFitMode = photoOpts.fitMode,
        .photoMaxRes = photoOpts.maxResolution,
        .style = Config::LiveHudStyle,
        .sourceWidth = rtWidth,
        .sourceHeight = rtHeight,
        .supersample = static_cast<float>(Config::liveSupersampleRatio),
        .seekStep = GetSkipSeconds(),
        .playbackRate = 1.0f,
        .currentTime = 0.0,
        .duration = 0.0,
        .recordingSeconds = LifecycleState::GetRecordingSeconds(),
        .musicTitle = track.title,
        .musicArtist = track.artist,
    };
}

void PushTimelineSnapshot(const TimelineSnapshot& snap, bool ended) {
    auto state = BuildBaseHudState();
    state.playing = !snap.paused && snap.currentTime < snap.duration;
    state.ended = ended;
    state.currentTime = snap.currentTime;
    state.duration = snap.duration;
    LiveBarHost::PushState(state);
}

void PublishState(bool ended = false) {
    const auto snap = QueryTimeline(false);
    if (!snap.hasPresenter) {
        if (LifecycleState::IsLiveActive()) {
            LiveBarHost::PushState(BuildBaseHudState());
        }
        return;
    }
    if (!snap.validTimes) return;
    PushTimelineSnapshot(snap, ended);
}

void PollState() {
    const auto snap = QueryTimeline(true);
    if (!snap.validTimes || snap.duration <= 0.0) return;
    PushTimelineSnapshot(snap, snap.ended);
}

// -------------------- Command Dispatch --------------------

void DispatchCommand(const CommandMessage& cmd) {
    if (LifecycleState::IsRecordingOrPending() && cmd.command != Command::Play) {
        // The time lock owns the timeline; only resuming is harmless while recording.
        log_write<true>(L"[playback] command ignored while recording: {}\n", static_cast<int>(cmd.command));
        return;
    }

    switch (cmd.command) {
    case Command::Play:
        Play();
        break;
    case Command::Pause:
        Pause();
        break;
    case Command::TogglePlay:
        TogglePause();
        break;
    case Command::Seek:
        Seek(cmd.value);
        break;
    case Command::Backward:
        SeekBackward();
        break;
    case Command::Forward:
        SeekForward();
        break;
    case Command::CycleExpand: {
        Render::CycleLiveExpandMode();
        const Render::LiveExpandMode mode = Config::LiveExpandMode;
        log_write<true>(L"[playback] Command: Cycle Live Expand Mode -> {}\n", static_cast<int>(mode));
        PublishState();
        break;
    }
    case Command::SetExpandMode: {
        const int raw = static_cast<int>(cmd.value);
        Render::LiveExpandMode mode{};
        if (!std::isfinite(cmd.value) || cmd.value != static_cast<double>(raw) ||
            !Config::TryConvertToEnum(raw, mode)) {
            log_write<true>(L"[playback] Command: Ignored invalid Live Expand Mode {}\n", cmd.value);
            break;
        }
        Render::SetLiveExpandMode(mode, true);
        log_write<true>(L"[playback] Command: Set Live Expand Mode -> {}\n", raw);
        PublishState();
        break;
    }
    case Command::CycleSweat: {
        Sweat::Cycle(true);
        const auto mode = Sweat::GetMode();
        log_write<true>(L"[playback] Command: Cycle Sweat Level -> {}\n", static_cast<int>(mode));
        PublishState();
        break;
    }
    case Command::SetSweat: {
        const int raw = static_cast<int>(cmd.value);
        Sweat::Mode mode{};
        if (!std::isfinite(cmd.value) || cmd.value != static_cast<double>(raw) ||
            !Config::TryConvertToEnum(raw, mode)) {
            log_write<true>(L"[playback] Command: Ignored invalid Sweat Level {}\n", cmd.value);
            break;
        }
        Sweat::SetMode(mode, true);
        log_write<true>(L"[playback] Command: Set Sweat Level -> {}\n", raw);
        PublishState();
        break;
    }
    case Command::SetSupersample: {
        const float ratio = static_cast<float>(cmd.value);
        Config::liveSupersampleRatio = ratio;
        Config::SaveConfig();
        log_write<true>(L"[playback] Command: Set Live Supersample Ratio -> {:.2f}x\n", ratio);
        Render::VLSRP::UpdateRenderTarget();
        PublishState();
        break;
    }
    case Command::SetPhotoConfig: {
        const int ratio = cmd.extra1;
        const int fit = cmd.extra2;
        const int maxRes = static_cast<int>(cmd.value);
        Render::LivePhoto::SetOptions(ratio, fit, maxRes);
        log_write<true>(
            L"[playback] Command: Set Photo Config -> ratio={}, fitMode={}, maxRes={}\n", ratio, fit, maxRes
        );
        PublishState();
        break;
    }
    }
}

bool HandleHudWindowMessage(UINT message, WPARAM, LPARAM lParam) {
    if (message == kPollMessage) {
        PollState();
        return true;
    }
    if (message != kCommandMessage) return false;

    auto* command = reinterpret_cast<CommandMessage*>(lParam);
    if (command) {
        DispatchCommand(*command);
        delete command;
    }
    return true;
}

// -------------------- Event & Hotkey Subscriptions --------------------

AutoInit _initLiveHudBridge{[] {
    HookEngine::AddMessageFilter(HandleHudWindowMessage);

    HookEngine::KeyDown.subscribe([](const KeyEvent& e) {
        if (e.isRepeat || !Config::enabled) return;
        if (LifecycleState::IsRecordingOrPending()) return;
        if (e.key == VK_F7 && !e.ctrl && !e.shift && !e.alt) {
            LiveBarHost::Toggle();
        }
    });

    static bool lastIsLive = false;
    LifecycleState::SceneChanged.subscribe([](bool isLive, bool) {
        if (isLive == lastIsLive) return;
        lastIsLive = isLive;

        if (isLive) {
            if (Config::LivePlaybackAutoOpen && LifecycleState::IsStandaloneLiveActive()) LiveBarHost::Open();
        } else {
            LiveBarHost::Close();
        }
    });

    StateChanged.subscribe([](bool ended) { PublishState(ended); });
    Metadata::Changed.subscribe([] { PublishState(); });
    Render::LiveExpandModeChanged.subscribe([](Render::LiveExpandMode) { PublishState(); });
    HookEngine::ConfigChanged.subscribe([] { PublishState(); });
}};

} // namespace

// ==================== Public API ====================

void PostCommand(Command command, double value, int extra1, int extra2) {
    HWND hwnd = GetHWnd();
    if (!hwnd || !IsWindow(hwnd)) return;

    auto* message = new CommandMessage{command, value, extra1, extra2};
    if (!PostMessageW(hwnd, kCommandMessage, 0, reinterpret_cast<LPARAM>(message))) {
        delete message;
    }
}

void RequestStatePoll() {
    HWND hwnd = GetHWnd();
    if (hwnd && IsWindow(hwnd)) PostMessageW(hwnd, kPollMessage, 0, 0);
}

} // namespace Live::Playback
