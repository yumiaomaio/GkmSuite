/**
 * @file coordinator.cpp
 * @brief Central layout event coordinator reacting to scene and orientation transitions.
 *
 * Key Mechanisms:
 * - Decoupled Lifecycle Mediation: Bridges high-level lifecycle changes (SceneChanged,
 *   OrientChanged) to concrete layout engines (Layout::Live, Layout::Adv).
 * - Mode Arbitration: Live mode applies AspectRatioFitters while preserving paused ADV snapshots;
 *   ADV exit fully clears cached transforms to prevent stale state on re-entry.
 * - Hot-Switching: Binds F9 hotkey to synchronize 3D camera/RT and 2D canvas layouts.
 */

#include "state/state_core.hpp"
#include "state/lifecycle_state.hpp"
#include "core/config/main.hpp"
#include "core/hook_registry.hpp"
#include "core/hook_engine.hpp"
#include "core/util/lang.hpp"
#include "render/coordinator.hpp"
#include "landscape/layout/adv.hpp"
#include "landscape/layout/live.hpp"
#include "view/toast/toast_overlay.hpp"

#include <windows.h>

namespace {

// ==================== Internal State ====================
bool wasLive = false;

// ==================== Implementation & Slices ====================

// -------------------- Scene Change Dispatch --------------------

void OnSceneChange(bool isLive, bool isAdvPlaying) {
    if (wasLive && !isLive) {
        Layout::Live::Restore();
    }
    wasLive = isLive;

    if (isLive) {
        Layout::Adv::Restore(false);
        Layout::Live::Apply();
        return;
    }

    if (!isAdvPlaying) {
        LifecycleState::SetHorizontalAdvActive(false);
        Layout::Adv::Restore(true);
        Layout::Live::Restore();
        return;
    }

    if (Config::AdvExpand) {
        Layout::Adv::Apply();
    } else {
        Layout::Adv::Restore(false);
    }
}

// -------------------- Orientation Change Dispatch --------------------

void OnOrientChange(State::Orient, State::Orient newOrient) {
    if (newOrient == State::O_LANDSCAPE) {
        Layout::Adv::Apply();
        Layout::Live::Apply();
    } else {
        Layout::Adv::Restore(true);
        Layout::Live::Restore();
    }
}

// -------------------- Event Subscriptions & Hotkeys --------------------

AutoInit _subScene{[] { LifecycleState::SceneChanged.subscribe(OnSceneChange); }};

AutoInit _subOrient{[] { State::OrientChanged.subscribe(OnOrientChange); }};

AutoInit _subLiveExpand{[] {
    Render::LiveExpandModeChanged.subscribe([](Render::LiveExpandMode mode) {
        if (mode != Render::LiveExpandMode::Native) {
            Layout::Live::Apply();
        } else {
            Layout::Live::Restore();
        }
    });
}};

AutoInit _subAdvExpand{[] {
    Render::AdvExpandChanged.subscribe([](bool enabled) {
        if (enabled) {
            Layout::Adv::Apply();
        } else {
            Layout::Adv::Restore(false);
        }
    });
}};

AutoInit _subAdv2DScene{[] {
    Layout::Adv::Scene2DChanged.subscribe([] {
        if (!LifecycleState::IsAdvActive() || LifecycleState::IsLiveActive()) return;
        if (Config::AdvExpand) {
            Layout::Adv::Apply();
        }
    });
}};

AutoInit _subConfigChanged{[] {
    HookEngine::ConfigChanged.subscribe([] {
        if (!LifecycleState::IsAdvActive() || LifecycleState::IsLiveActive()) return;
        if (Config::AdvExpand) {
            Layout::Adv::Apply();
        } else {
            Layout::Adv::Restore(false);
        }
    });
}};

void ToggleAdvExpandWithToast() {
    Render::ToggleAdvExpand();
    if (LifecycleState::IsHorizontalAdvActive()) return;

    const bool expanded = Config::AdvExpand;
    GlobalToast::ShowWithTag(
        L"ADV",
        Lang::IsChinese() ? (expanded ? L"横屏铺满" : L"原始比例")
                          : (expanded ? L"Widescreen Fill" : L"Original Aspect"),
        expanded ? GlobalToast::Tone::Success : GlobalToast::Tone::Neutral, 1400
    );
}

AutoInit _initExpandHotkeys{[] {
    HookEngine::KeyDown.subscribe([](const KeyEvent& e) {
        if (e.isRepeat || !Config::enabled) return;
        // Recording freezes the render target; expand changes would invalidate the capture.
        if (LifecycleState::IsRecordingOrPending()) return;
        if (e.key == VK_F9 && !e.ctrl && !e.shift && !e.alt) {
            if (LifecycleState::IsLiveActive()) {
                Render::CycleLiveExpandMode();
            } else if (LifecycleState::IsAdvActive()) {
                ToggleAdvExpandWithToast();
            }
        }
    });
}};

} // namespace
