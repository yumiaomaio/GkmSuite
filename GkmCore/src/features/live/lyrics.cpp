/**
 * @file lyrics.cpp
 * @brief Persists the Live lyrics visibility toggle across sessions.
 *
 * Hooks LiveSceneContentView.SetLyricsTextActive because SetLyricsActive is inlined into the
 * button callback; restores via original SetLyricsActive after InitializeView so the model flag,
 * button caption, and root state stay in sync.
 */

#include "core/config/main.hpp"
#include "core/hook_engine.hpp"
#include "core/hook_registry.hpp"
#include "core/util/log.hpp"
#include "il2cpp/types.hpp"
#include "state/lifecycle_state.hpp"

#include <atomic>

namespace {

// ==================== Constants & Types ====================
constexpr bool kLog = true;

// ==================== IL2CPP Metadata Reflection ====================
il2cpp::AutoClass _clsLiveScenePresenter{"LiveScenePresenter", "Campus.Live", "Assembly-CSharp"};
il2cpp::AutoClass _clsLiveSceneContentView{"LiveSceneContentView", "Campus.Live", "Assembly-CSharp"};

// ==================== Internal State ====================
std::atomic<bool> applyingRestore{false};
void* restoredPresenter = nullptr;
bool currentLyricsActive = false;
bool hasLiveState = false;

// ==================== Hook Declarations & Orig ====================
void SetLyricsActive_Hook(void* self, bool isActive, const MethodInfo* method);
decltype(&SetLyricsActive_Hook) SetLyricsActive_Orig = nullptr;

void SetLyricsTextActive_Hook(void* self, bool isActive, const MethodInfo* method);
decltype(&SetLyricsTextActive_Hook) SetLyricsTextActive_Orig = nullptr;

void InitializeView_Hook(void* self, const MethodInfo* method);
decltype(&InitializeView_Hook) InitializeView_Orig = nullptr;

// ==================== Auto Registration ====================
// Inlined into the button callback; hooked to keep the original callable for restore.
AutoHookMethod _regSetLyricsActive{
    &_clsLiveScenePresenter, "SetLyricsActive", {"System.Boolean"},
    SetLyricsActive_Hook, &SetLyricsActive_Orig
};

AutoHookMethod _regSetLyricsTextActive{
    &_clsLiveSceneContentView, "SetLyricsTextActive", {"System.Boolean"},
    SetLyricsTextActive_Hook, &SetLyricsTextActive_Orig
};

AutoHookMethod _regInitializeView{
    &_clsLiveScenePresenter, "InitializeView", 0,
    InitializeView_Hook, &InitializeView_Orig
};

// ==================== Implementation & Slices ====================

void RememberState(bool isActive) {
    if (applyingRestore.load(std::memory_order_acquire)) return;
    currentLyricsActive = isActive;
    hasLiveState = true;
    if (!Config::enabled || !Config::LiveLyricsRemember) return;
    if (Config::LiveLyricsEnabled.value == isActive) return;

    Config::LiveLyricsEnabled = isActive;
    Config::SaveConfig();
    log_write<kLog>(L"[lyrics] remember: {}\n", isActive ? L"visible" : L"hidden");
}

// Campus.Live.LiveScenePresenter.SetLyricsActive
void SetLyricsActive_Hook(void* self, bool isActive, const MethodInfo* method) {
    RememberState(isActive);
    SetLyricsActive_Orig(self, isActive, method);
}

// Campus.Live.LiveSceneContentView.SetLyricsTextActive
void SetLyricsTextActive_Hook(void* self, bool isActive, const MethodInfo* method) {
    RememberState(isActive);
    SetLyricsTextActive_Orig(self, isActive, method);
}

// Campus.Live.LiveScenePresenter.InitializeView
void InitializeView_Hook(void* self, const MethodInfo* method) {
    InitializeView_Orig(self, method);

    currentLyricsActive = false;
    hasLiveState = true;

    log_write<kLog>(L"[lyrics] InitializeView (remember={})\n",
        Config::LiveLyricsRemember ? L"on" : L"off");

    if (!Config::enabled || !Config::LiveLyricsRemember) return;
    if (restoredPresenter == self) return;
    restoredPresenter = self;

    // InitializeView always hides the root, so only "visible" needs restoring.
    if (!Config::LiveLyricsEnabled || !SetLyricsActive_Orig) {
        log_write<kLog>(L"[lyrics] restore: keep hidden\n");
        return;
    }

    struct RestoreGuard {
        RestoreGuard() { applyingRestore.store(true, std::memory_order_release); }
        ~RestoreGuard() { applyingRestore.store(false, std::memory_order_release); }
    } guard;
    SetLyricsActive_Orig(self, true, nullptr);
    currentLyricsActive = true;
    log_write<kLog>(L"[lyrics] restore: visible\n");
}

AutoInit _subLyricsLifecycle{[] {
    LifecycleState::SceneChanged.subscribe([](bool isLive, bool) {
        if (!isLive) {
            restoredPresenter = nullptr;
            hasLiveState = false;
            currentLyricsActive = false;
        }
    });
    HookEngine::ConfigChanged.subscribe([] {
        if (!Config::enabled || !Config::LiveLyricsRemember || !hasLiveState) return;
        if (Config::LiveLyricsEnabled.value == currentLyricsActive) return;

        Config::LiveLyricsEnabled = currentLyricsActive;
        Config::SaveConfig();
        log_write<kLog>(L"[lyrics] sync current state on enable: {}\n",
            currentLyricsActive ? L"visible" : L"hidden");
    });
}};

} // namespace
