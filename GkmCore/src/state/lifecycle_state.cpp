/**
 * @file lifecycle_state.cpp
 * @brief High-level lifecycle state machine and session arbitration for ADV and Live scenes.
 *
 * Key Mechanisms:
 * - Atomic State Transitions: Enter/Exit methods atomically commit multi-flag changes and notify SceneChanged once.
 * - Session Generation Guard: Increments advSession per dialogue to ignore stale Exit callbacks from recycled
 * presenters.
 * - Mode Priority: Prioritizes embedded Live while preserving background ADV state for resumption upon return.
 */

#include "state/lifecycle_state.hpp"
#include "core/util/log.hpp"

// ==================== Constants & Types ====================
constexpr bool kLog = true;

// ==================== Implementation & Slices ====================

// -------------------- Scene Notification --------------------
void LifecycleState::NotifyScene() {
    SceneChanged.publish(liveActive.load(std::memory_order_acquire), advActive);
}

// -------------------- Atomic Lifecycle Transitions --------------------

void LifecycleState::EnterAdv(void* presenter, bool isHorizontal, std::wstring_view source) {
    ++advSession;
    advPresenter = presenter;
    advPresenterSession = advSession;
    horizontalAdvActive = isHorizontal;
    horizontalVideoActive = false;
    embeddedLiveActive = false;
    liveActive = standaloneLiveActive;

    log_write<kLog && kVerboseLog>(
        L"[adv] session {} begin source={} presenter={:p} isHorizontal={}\n", advSession, source, presenter,
        static_cast<int>(isHorizontal)
    );

    if (!advActive) {
        advActive = true;
        log_write<kLog>(L"[state] ADV playback: 1\n");
        NotifyScene();
    } else {
        log_write<kLog && kVerboseLog>(L"[state] ADV replay notification (already playing)\n");
        NotifyScene();
    }
}

void LifecycleState::ExitAdv(void* presenter) {
    if (!advActive && !embeddedLiveActive && !horizontalAdvActive && !advPresenter) return;

    if (!presenter || advPresenter == presenter) {
        log_write<kLog && kVerboseLog>(L"[adv] Base owner cleared: {:p}/{}\n", advPresenter, advPresenterSession);
        advPresenter = nullptr;
        advPresenterSession = 0;
    }

    horizontalAdvActive = false;
    horizontalVideoActive = false;
    embeddedLiveActive = false;
    advActive = false;
    liveActive = standaloneLiveActive;

    log_write<kLog>(L"[state] ADV playback: 0\n");
    NotifyScene();
}

void LifecycleState::EnterLive(void* presenter) {
    SetLiveScenePresenter(presenter);
    standaloneLiveActive = true;
    liveActive = true;
    log_write<kLog>(L"[state] Standalone Live: 1\n");
    NotifyScene();
}

void LifecycleState::ExitLive(void* presenter) {
    if (!standaloneLiveActive && !liveScenePresenter) return;
    ClearLiveScenePresenter(presenter);
    standaloneLiveActive = false;
    liveActive = embeddedLiveActive;
    log_write<kLog>(L"[state] Standalone Live: 0\n");
    NotifyScene();
}

// -------------------- Granular Mutators & Session Tracking --------------------

void LifecycleState::BeginAdvSession(void* presenter, std::wstring_view source) {
    ++advSession;
    log_write<kLog && kVerboseLog>(L"[adv] session {} begin source={} presenter={:p}\n", advSession, source, presenter);
}

void LifecycleState::SetAdvPresenter(void* presenter) {
    if (advPresenter == presenter && advPresenterSession == advSession) return;
    log_write<kLog && kVerboseLog>(
        L"[adv] Base owner: {:p}/{} -> {:p}/{}\n", advPresenter, advPresenterSession, presenter, advSession
    );
    advPresenter = presenter;
    advPresenterSession = advSession;
}

void LifecycleState::ClearAdvPresenter(void* presenter) {
    if (advPresenter != presenter) return;
    log_write<kLog && kVerboseLog>(L"[adv] Base owner cleared: {:p}/{}\n", presenter, advPresenterSession);
    advPresenter = nullptr;
    advPresenterSession = 0;
}

void LifecycleState::SetAdvActive(bool active) {
    if (advActive != active) {
        advActive = active;
        if (!active) {
            horizontalAdvActive = false;
            horizontalVideoActive = false;
        }
        log_write<kLog>(L"[state] ADV playback: {}\n", static_cast<int>(active));
        NotifyScene();
    }
}

void LifecycleState::SetHorizontalVideoActive(bool active) {
    if (horizontalVideoActive == active) return;
    horizontalVideoActive = active;
    log_write<kLog>(L"[state] ADV horizontal video: {}\n", active);
    NotifyScene();
}

void LifecycleState::NotifyAdvReplay() {
    log_write<kLog && kVerboseLog>(L"[state] ADV replay notification (already playing)\n");
    NotifyScene();
}

// -------------------- Presenter & Mode Management --------------------

void LifecycleState::SetLiveScenePresenter(void* presenter) {
    if (liveScenePresenter == presenter) return;
    log_write<kLog>(L"[live] LiveScenePresenter: {:p} -> {:p}\n", liveScenePresenter, presenter);
    liveScenePresenter = presenter;
}

void LifecycleState::ClearLiveScenePresenter(void* presenter) {
    if (!presenter || liveScenePresenter == presenter) {
        log_write<kLog>(L"[live] LiveScenePresenter cleared: {:p}\n", liveScenePresenter);
        liveScenePresenter = nullptr;
    }
}

void LifecycleState::SetStandaloneLiveActive(bool active) {
    if (standaloneLiveActive == active) return;
    standaloneLiveActive = active;
    log_write<kLog>(L"[state] Standalone Live: {}\n", active);
    UpdateLiveActive();
}

void LifecycleState::SetEmbeddedLiveActive(bool active) {
    if (embeddedLiveActive == active) return;
    embeddedLiveActive = active;
    log_write<kLog>(L"[state] Embedded Live: {}\n", active);
    UpdateLiveActive();
}

void LifecycleState::UpdateLiveActive() {
    bool newVal = standaloneLiveActive || embeddedLiveActive;
    if (liveActive != newVal) {
        liveActive = newVal;
        log_write<kLog>(
            L"[state] Live active: {} (standalone={} embedded={})\n", newVal, standaloneLiveActive, embeddedLiveActive
        );
        NotifyScene();
    }
}
