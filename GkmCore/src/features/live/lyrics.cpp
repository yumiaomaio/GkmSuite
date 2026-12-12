/**
 * @file lyrics.cpp
 * @brief Persists the Live lyrics visibility toggle across sessions.
 *
 * Key Mechanisms:
 * - Capture On The Real Funnel: The button callback inlines LiveScenePresenter.SetLyricsActive, so
 *   that method is never entered at runtime. Recording therefore hooks
 *   LiveSceneContentView.SetLyricsTextActive, which every toggle call passes through.
 * - Deferred Re-Apply: Restores the remembered value after LiveScenePresenter.InitializeView, since
 *   the native view unconditionally hides the lyrics root during initialization. The restore calls
 *   the original SetLyricsActive, which keeps model flag, button caption and root state in sync.
 * - Reentry Guard: Restore runs under a flag so the capture path does not record our own apply;
 *   a presenter pointer guard limits it to one apply per Live session.
 */

#include "core/config/main.hpp"
#include "core/hook_registry.hpp"
#include "core/util/event.hpp"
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

// ==================== Hook Declarations & Orig ====================
void SetLyricsActive_Hook(void* self, bool isActive, const MethodInfo* method);
decltype(&SetLyricsActive_Hook) SetLyricsActive_Orig = nullptr;

void SetLyricsTextActive_Hook(void* self, bool isActive, const MethodInfo* method);
decltype(&SetLyricsTextActive_Hook) SetLyricsTextActive_Orig = nullptr;

void InitializeView_Hook(void* self, const MethodInfo* method);
decltype(&InitializeView_Hook) InitializeView_Orig = nullptr;

// ==================== Auto Registration ====================
// Never entered by the game (inlined into the button callback); kept for full-fidelity restore.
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

// ==================== Internal State ====================
std::atomic<bool> applyingRestore{false};
// Presenter instance already restored in this Live session; game thread only.
void* restoredPresenter = nullptr;

// ==================== Implementation ====================

void RememberState(bool isActive) {
    if (applyingRestore.load(std::memory_order_acquire)) return;
    if (!Config::enabled || !Config::LiveLyricsRemember) return;
    if (Config::LiveLyricsEnabled.value == isActive) return;

    Config::LiveLyricsEnabled = isActive;
    Config::SaveConfig();
    log_write<kLog>(L"[lyrics] remember: {}\n", isActive ? L"visible" : L"hidden");
}

void SetLyricsActive_Hook(void* self, bool isActive, const MethodInfo* method) {
    RememberState(isActive);
    SetLyricsActive_Orig(self, isActive, method);
}

void SetLyricsTextActive_Hook(void* self, bool isActive, const MethodInfo* method) {
    RememberState(isActive);
    SetLyricsTextActive_Orig(self, isActive, method);
}

void InitializeView_Hook(void* self, const MethodInfo* method) {
    InitializeView_Orig(self, method);

    log_write<kLog>(L"[lyrics] InitializeView (remember={})\n",
        Config::LiveLyricsRemember ? L"on" : L"off");

    if (!Config::enabled || !Config::LiveLyricsRemember) return;
    if (restoredPresenter == self) return;
    restoredPresenter = self;

    // Native initialization always hides the root, so only an explicit "visible" needs restoring.
    if (!Config::LiveLyricsEnabled || !SetLyricsActive_Orig) {
        log_write<kLog>(L"[lyrics] restore: keep hidden\n");
        return;
    }

    applyingRestore.store(true, std::memory_order_release);
    SetLyricsActive_Orig(self, true, nullptr);
    applyingRestore.store(false, std::memory_order_release);
    log_write<kLog>(L"[lyrics] restore: visible\n");
}

// Reset the per-presenter guard once the Live session ends.
AutoInit _subSceneChanged{[] {
    LifecycleState::SceneChanged.subscribe([](bool isLive, bool) {
        if (!isLive) restoredPresenter = nullptr;
    });
}};

} // namespace
