/**
 * @file lifecycle_events.cpp
 * @brief Hooks for game lifecycle events to track active ADV playback and Live stages.
 *
 * Key Mechanisms:
 * - ADV Presenter & Session Guard: Intercepts AdvPresenterBase.Play/Stop/OnEndAsync; validates
 *   presenter session identity to prevent stale instances from terminating active dialogue early.
 * - Live Lifecycle Tracking: Hooks LiveScenePresenter (standalone Live) and LiveManager/UIManager
 *   (embedded in-story Live) to reliably update LifecycleState liveActive flag.
 */

#include "state/lifecycle_state.hpp"
#include "core/hook_registry.hpp"
#include "core/util/log.hpp"
#include "il2cpp/types.hpp"

namespace {

// ==================== Constants & Types ====================
constexpr bool kLog = true;

// ==================== IL2CPP Metadata Reflection ====================
il2cpp::AutoClass _clsAdvEngine{"ADVEngine", "Campus.ADV", "ADV.Runtime"};
il2cpp::AutoClass _clsVerticalAdv{"VerticalAdvPresenter", "Campus.Common", "Assembly-CSharp"};
il2cpp::AutoClass _clsAdvPresenterBase{"AdvPresenterBase", "Campus.Common", "Assembly-CSharp"};
il2cpp::AutoClass _clsAdvPresenterExt{"AdvPresenterBaseExtensions", "Campus.Common", "Assembly-CSharp"};
il2cpp::AutoClass _clsHorz{"HorizontalAdvPresenter", "Campus.Common", "Assembly-CSharp"};
il2cpp::AutoClass _clsSimpleHorz{"SimpleHorizontalAdvPresenter", "Campus.Common", "Assembly-CSharp"};
il2cpp::AutoClass _clsLiveScenePresenter{"LiveScenePresenter", "Campus.Live", "Assembly-CSharp"};
il2cpp::AutoClass _clsLiveMgr{"LiveManager", "Campus.ADV", "ADV.Runtime"};
il2cpp::AutoClass _clsUIMgr{"UIManager", "Campus.ADV", "ADV.Runtime"};

il2cpp::AutoField _offAdvEngineType{&_clsAdvEngine, "_engineType"};

// ==================== Hook Declarations & Orig ====================

// -------------------- ADV Hook Declarations --------------------
void AdvEngine_OnPlay_Hook(void* self, const MethodInfo* method);
decltype(&AdvEngine_OnPlay_Hook) AdvEngine_OnPlay_Orig = nullptr;

void AdvEngine_OnStop_Hook(void* self, const MethodInfo* method);
decltype(&AdvEngine_OnStop_Hook) AdvEngine_OnStop_Orig = nullptr;

void VerticalAdv_OnPlay_Hook(void* self, const MethodInfo* method);
decltype(&VerticalAdv_OnPlay_Hook) VerticalAdv_OnPlay_Orig = nullptr;

void AdvPresenterBase_Play_Hook(void* self, const MethodInfo* method);
decltype(&AdvPresenterBase_Play_Hook) AdvPresenterBase_Play_Orig = nullptr;

void AdvPresenterBase_Stop_Hook(void* self, const MethodInfo* method);
decltype(&AdvPresenterBase_Stop_Hook) AdvPresenterBase_Stop_Orig = nullptr;

void* AdvPresenterBaseExt_OnEndAsync_Hook(void* advPresenter, void* cancellationToken, const MethodInfo* method);
decltype(&AdvPresenterBaseExt_OnEndAsync_Hook) AdvPresenterBaseExt_OnEndAsync_Orig = nullptr;

// -------------------- Live Hook Declarations --------------------
void LiveScenePresenter_OnLiveStart_Hook(void* self, const MethodInfo* method);
decltype(&LiveScenePresenter_OnLiveStart_Hook) LiveScenePresenter_OnLiveStart_Orig = nullptr;

void LiveScenePresenter_OnFinalize_Hook(void* self, const MethodInfo* method);
decltype(&LiveScenePresenter_OnFinalize_Hook) LiveScenePresenter_OnFinalize_Orig = nullptr;

void LiveManager_PlayLive_Hook(void* self, const MethodInfo* method);
decltype(&LiveManager_PlayLive_Hook) LiveManager_PlayLive_Orig = nullptr;

void LiveManager_StopLive_Hook(void* self, const MethodInfo* method);
decltype(&LiveManager_StopLive_Hook) LiveManager_StopLive_Orig = nullptr;

void LiveManager_SkipLive_Hook(void* self, const MethodInfo* method);
decltype(&LiveManager_SkipLive_Hook) LiveManager_SkipLive_Orig = nullptr;

void UIManager_ToggleHorizontalLiveMode_Hook(void* self, bool isEnabled, const MethodInfo* method);
decltype(&UIManager_ToggleHorizontalLiveMode_Hook) UIManager_ToggleHorizontalLiveMode_Orig = nullptr;

void UIManager_ToggleHorizontalVideoMode_Hook(void* self, bool isEnabled, const MethodInfo* method);
decltype(&UIManager_ToggleHorizontalVideoMode_Hook) UIManager_ToggleHorizontalVideoMode_Orig = nullptr;

// ==================== Auto Registration ====================

// -------------------- ADV Hook Registration --------------------
AutoHookMethod _regAdvEngineOnPlay{&_clsAdvEngine, "OnPlay", 0, AdvEngine_OnPlay_Hook, &AdvEngine_OnPlay_Orig};
AutoHookMethod _regAdvEngineOnStop{&_clsAdvEngine, "OnStop", 0, AdvEngine_OnStop_Hook, &AdvEngine_OnStop_Orig};
AutoHookMethod _regVerticalAdvOnPlay{&_clsVerticalAdv, "OnPlay", 0, VerticalAdv_OnPlay_Hook, &VerticalAdv_OnPlay_Orig};
AutoHookMethod _regAdvPresenterBasePlay{
    &_clsAdvPresenterBase, "Play", 0, AdvPresenterBase_Play_Hook, &AdvPresenterBase_Play_Orig
};
AutoHookMethod _regAdvPresenterBaseStop{
    &_clsAdvPresenterBase, "Stop", 0, AdvPresenterBase_Stop_Hook, &AdvPresenterBase_Stop_Orig
};
AutoHookMethod _regAdvPresenterBaseExtOnEndAsync{
    &_clsAdvPresenterExt,
    "OnEndAsync",
    {"Campus.Common.AdvPresenterBase", "System.Threading.CancellationToken"},
    AdvPresenterBaseExt_OnEndAsync_Hook,
    &AdvPresenterBaseExt_OnEndAsync_Orig,
    il2cpp::kStaticFlag
};

// -------------------- Live Hook Registration --------------------
AutoHookMethod _regLiveScenePresenterOnLiveStart{
    &_clsLiveScenePresenter, "OnLiveStart", 0, LiveScenePresenter_OnLiveStart_Hook, &LiveScenePresenter_OnLiveStart_Orig
};
AutoHookMethod _regLiveScenePresenterOnFinalize{
    &_clsLiveScenePresenter, "OnFinalize", 0, LiveScenePresenter_OnFinalize_Hook, &LiveScenePresenter_OnFinalize_Orig
};
AutoHookMethod _regLiveManagerPlayLive{
    &_clsLiveMgr, "PlayLive", 0, LiveManager_PlayLive_Hook, &LiveManager_PlayLive_Orig
};
AutoHookMethod _regLiveManagerStopLive{
    &_clsLiveMgr, "StopLive", 0, LiveManager_StopLive_Hook, &LiveManager_StopLive_Orig
};
AutoHookMethod _regLiveManagerSkipLive{
    &_clsLiveMgr, "SkipLive", 0, LiveManager_SkipLive_Hook, &LiveManager_SkipLive_Orig
};
AutoHookMethod _regUIManagerToggleHorizontalLiveMode{
    &_clsUIMgr,
    "ToggleHorizontalLiveMode",
    {"System.Boolean"},
    UIManager_ToggleHorizontalLiveMode_Hook,
    &UIManager_ToggleHorizontalLiveMode_Orig
};
AutoHookMethod _regUIManagerToggleHorizontalVideoMode{
    &_clsUIMgr,
    "ToggleHorizontalVideoMode",
    {"System.Boolean"},
    UIManager_ToggleHorizontalVideoMode_Hook,
    &UIManager_ToggleHorizontalVideoMode_Orig
};

// ==================== Implementation & Slices ====================

// -------------------- ADV Lifecycle Hooks --------------------

// Campus.ADV.ADVEngine.OnPlay
void AdvEngine_OnPlay_Hook(void* self, const MethodInfo* method) {
    log_write<kLog && kVerboseLog>(L"[events] ADVEngine.OnPlay\n");
    AdvEngine_OnPlay_Orig(self, method);
    const int32_t* engineTypePtr = _offAdvEngineType.Ptr<int32_t>(self);
    const bool isHorizontal = (engineTypePtr && *engineTypePtr == 0);
    void* const owner =
        (LifecycleState::IsAdvActive() && LifecycleState::IsHorizontalAdvActive() == isHorizontal)
            ? LifecycleState::GetAdvPresenter()
            : nullptr;
    LifecycleState::EnterAdv(owner, isHorizontal, L"ADVEngine.OnPlay");
    LifecycleState::AdvEnginePlayed.publish(self);
}

// Campus.ADV.ADVEngine.OnStop
void AdvEngine_OnStop_Hook(void* self, const MethodInfo* method) {
    log_write<kLog && kVerboseLog>(L"[events] ADVEngine.OnStop\n");
    LifecycleState::AdvEngineStopped.publish(self);
    AdvEngine_OnStop_Orig(self, method);
}

// Campus.Common.VerticalAdvPresenter.OnPlay
void VerticalAdv_OnPlay_Hook(void* self, const MethodInfo* method) {
    log_write<kLog && kVerboseLog>(L"[events] VerticalAdv.OnPlay\n");
    VerticalAdv_OnPlay_Orig(self, method);
    LifecycleState::EnterAdv(nullptr, false, L"VerticalAdvPresenter.OnPlay");
}

// Campus.Common.AdvPresenterBase.Play
void AdvPresenterBase_Play_Hook(void* self, const MethodInfo* method) {
    AdvPresenterBase_Play_Orig(self, method);

    il2cpp::Class* objKlass = il2cpp::ObjectClass(self);
    bool isHorizontal = (objKlass && (objKlass == _clsHorz.klass || objKlass == _clsSimpleHorz.klass));
    log_write<kLog && kVerboseLog>(
        L"[events] AdvPresenterBase.Play() class={:p} isHorizontal={}\n", static_cast<const void*>(objKlass),
        static_cast<int>(isHorizontal)
    );
    LifecycleState::EnterAdv(self, isHorizontal, L"AdvPresenterBase.Play");
}

// Campus.Common.AdvPresenterBase.Stop
void AdvPresenterBase_Stop_Hook(void* self, const MethodInfo* method) {
    AdvPresenterBase_Stop_Orig(self, method);

    void* baseOwner = LifecycleState::GetAdvPresenter();
    const auto baseOwnerSession = LifecycleState::GetAdvPresenterSession();
    const auto activeSession = LifecycleState::GetAdvSession();
    if (!baseOwner) {
        log_write<kLog && kVerboseLog>(L"[events] Stop ignored: no Base owner self={:p} session={}\n", self, activeSession);
        return;
    }
    if (self != baseOwner || baseOwnerSession != activeSession) {
        log_write<kLog && kVerboseLog>(
            L"[events] Stop ignored: stale presenter self={:p} baseOwner={:p} ownerSession={} session={}\n", self,
            baseOwner, baseOwnerSession, activeSession
        );
        return;
    }
    log_write<kLog && kVerboseLog>(L"[events] ADV exit via Stop self={:p} session={}\n", self, activeSession);
    LifecycleState::ExitAdv(self);
}

// Campus.Common.AdvPresenterBaseExtensions.OnEndAsync
void* AdvPresenterBaseExt_OnEndAsync_Hook(void* advPresenter, void* cancellationToken, const MethodInfo* method) {
    void* baseOwner = LifecycleState::GetAdvPresenter();
    if (baseOwner && advPresenter != baseOwner) {
        log_write<kLog && kVerboseLog>(
            L"[events] OnEndAsync ignored: stale presenter self={:p} owner={:p} session={}\n", advPresenter,
            baseOwner, LifecycleState::GetAdvSession()
        );
        return AdvPresenterBaseExt_OnEndAsync_Orig(advPresenter, cancellationToken, method);
    }
    log_write<kLog && kVerboseLog>(
        L"[events] ADV exit via OnEndAsync (pre-Orig) self={:p} owner={:p} session={}\n", advPresenter, baseOwner,
        LifecycleState::GetAdvSession()
    );
    LifecycleState::ExitAdv(advPresenter);
    return AdvPresenterBaseExt_OnEndAsync_Orig(advPresenter, cancellationToken, method);
}

// -------------------- Live Lifecycle Hooks --------------------

// Campus.Live.LiveScenePresenter.OnLiveStart
void LiveScenePresenter_OnLiveStart_Hook(void* self, const MethodInfo* method) {
    log_write<kLog>(L"[events] LiveScenePresenter.OnLiveStart()\n");
    LiveScenePresenter_OnLiveStart_Orig(self, method);
    LifecycleState::EnterLive(self);
}

// Campus.Live.LiveScenePresenter.OnFinalize
void LiveScenePresenter_OnFinalize_Hook(void* self, const MethodInfo* method) {
    log_write<kLog>(L"[events] LiveScenePresenter.OnFinalize()\n");
    LifecycleState::ExitLive(self);
    LiveScenePresenter_OnFinalize_Orig(self, method);
}

// Campus.ADV.LiveManager.PlayLive
void LiveManager_PlayLive_Hook(void* self, const MethodInfo* method) {
    log_write<kLog>(L"[events] LiveManager.PlayLive()\n");
    LiveManager_PlayLive_Orig(self, method);
    LifecycleState::SetEmbeddedLiveActive(true);
}

// Campus.ADV.LiveManager.StopLive
void LiveManager_StopLive_Hook(void* self, const MethodInfo* method) {
    log_write<kLog>(L"[events] LiveManager.StopLive()\n");
    LifecycleState::SetEmbeddedLiveActive(false);
    LiveManager_StopLive_Orig(self, method);
}

// Campus.ADV.LiveManager.SkipLive
void LiveManager_SkipLive_Hook(void* self, const MethodInfo* method) {
    log_write<kLog>(L"[events] LiveManager.SkipLive()\n");
    LifecycleState::SetEmbeddedLiveActive(false);
    LiveManager_SkipLive_Orig(self, method);
}

// Campus.ADV.UIManager.ToggleHorizontalLiveMode
void UIManager_ToggleHorizontalLiveMode_Hook(void* self, bool isEnabled, const MethodInfo* method) {
    log_write<kLog>(L"[events] UIManager.ToggleHorizontalLiveMode({})\n", isEnabled);
    UIManager_ToggleHorizontalLiveMode_Orig(self, isEnabled, method);
    LifecycleState::SetEmbeddedLiveActive(isEnabled);
}

// Campus.ADV.UIManager.ToggleHorizontalVideoMode
void UIManager_ToggleHorizontalVideoMode_Hook(void* self, bool isEnabled, const MethodInfo* method) {
    log_write<kLog>(L"[events] UIManager.ToggleHorizontalVideoMode({})\n", isEnabled);
    UIManager_ToggleHorizontalVideoMode_Orig(self, isEnabled, method);
    LifecycleState::SetHorizontalVideoActive(isEnabled);
}

} // namespace
