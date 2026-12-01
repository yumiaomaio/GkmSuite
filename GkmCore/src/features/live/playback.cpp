/**
 * @file playback.cpp
 * @brief Live timeline playback controls, presenter discovery, and timeline hash defense.
 *
 * Key Mechanisms:
 * - Nested Presenter Navigation: Traverses `LiveScenePresenter` -> `_live` (`LivePresenter`) -> `_livePlayer`
 *   (`LivePlayerPresenter`) -> `_3dLive` (`Live3DPresenter`) for timeline playback and duration access.
 * - End-of-Timeline Clamping: Clamps seek target to `duration - 0.5s` to prevent Unity timeline evaluation
 *   deadlocks and audio clip freezes caused by terminal seeks.
 * - Audio Resumption on Seek: Explicitly unpauses playback after seeking if not paused, ensuring audio clock re-sync.
 * - Timeline Hash Defense: Guards `TrackAsset.CalculateItemsHash` and `GetTimeRangeHash` under SEH.
 */

#include "features/live/playback.hpp"

#include "core/config/main.hpp"
#include "core/hook_engine.hpp"
#include "core/hook_registry.hpp"
#include "core/util/log.hpp"
#include "il2cpp/types.hpp"
#include "state/lifecycle_state.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>

namespace Live::Playback {
namespace {

// ==================== IL2CPP Metadata Reflection ====================
using Pause_t = void (*)(void* self, const MethodInfo* method);
using UnPause_t = void (*)(void* self, const MethodInfo* method);
using GetTimelineTime_t = float (*)(void* self, const MethodInfo* method);
using Seek_t = void (*)(void* self, float timelineTime, const MethodInfo* method);

il2cpp::AutoClass _clsScenePresenter{"LiveScenePresenter", "Campus.Live", "Assembly-CSharp"};
il2cpp::AutoClass _clsLivePresenter{"LivePresenter", "Campus.Live", "Assembly-CSharp"};
il2cpp::AutoClass _clsLivePlayerPresenter{"LivePlayerPresenter", "Campus.Live", "Assembly-CSharp"};
il2cpp::AutoClass _clsLive3DPresenter{"Live3DPresenter", "Campus.Live", "Assembly-CSharp"};
il2cpp::AutoClass _clsLiveModel{"LiveModel", "Campus.Live", "Assembly-CSharp"};
il2cpp::AutoClass _clsLiveExecutionData{"LiveExecutionData", "Campus.Live.Data", "Assembly-CSharp"};
il2cpp::AutoClass _clsTrackAsset{"TrackAsset", "UnityEngine.Timeline", "Unity.Timeline"};

il2cpp::AutoField _offLive{&_clsScenePresenter, "_live"};
il2cpp::AutoField _offSceneLivePlayer{&_clsScenePresenter, "_livePlayer"};
il2cpp::AutoField _offLivePresenterPlayer{&_clsLivePresenter, "_livePlayer"};
il2cpp::AutoField _off3DLive{&_clsLivePlayerPresenter, "_3dLive"};
il2cpp::AutoField _offDuration{&_clsLive3DPresenter, "<Duration>k__BackingField"};
il2cpp::AutoField _offLiveModel{&_clsLivePresenter, "_model"};
il2cpp::AutoField _offExecutionData{&_clsLiveModel, "<ExecutionData>k__BackingField"};
il2cpp::AutoField _offIsPause{&_clsLiveExecutionData, "<IsPause>k__BackingField"};

il2cpp::AutoMethod<GetTimelineTime_t> _fnGetTimelineTime{&_clsLive3DPresenter, "get_TimelineTime", 0};
il2cpp::AutoMethod<Pause_t> _fnPause{&_clsLivePresenter, "Pause", 0};
il2cpp::AutoMethod<UnPause_t> _fnUnPause{&_clsLivePresenter, "UnPause", 0};
il2cpp::AutoMethod<Seek_t> _fnSeek{&_clsLivePresenter, "Seek", {"System.Single"}};

// ==================== Internal State ====================
std::atomic stepSeconds{10.0f};

void* currentLivePresenter = nullptr;
bool isPaused = false;
bool endedSent = false;

// ==================== Hook Declarations & Orig ====================
void LiveScenePresenter_SetEvent_Hook(void* self, const MethodInfo* method);
decltype(&LiveScenePresenter_SetEvent_Hook) LiveScenePresenter_SetEvent_Orig = nullptr;

void LivePresenter_Pause_Hook(void* self, const MethodInfo* method);
decltype(&LivePresenter_Pause_Hook) LivePresenter_Pause_Orig = nullptr;

void LivePresenter_UnPause_Hook(void* self, const MethodInfo* method);
decltype(&LivePresenter_UnPause_Hook) LivePresenter_UnPause_Orig = nullptr;

void LivePresenter_SetIsPause_Hook(void* self, bool isPauseVal, const MethodInfo* method);
decltype(&LivePresenter_SetIsPause_Hook) LivePresenter_SetIsPause_Orig = nullptr;

int TrackAsset_CalculateItemsHash_Hook(void* self, const MethodInfo* method);
decltype(&TrackAsset_CalculateItemsHash_Hook) TrackAsset_CalculateItemsHash_Orig = nullptr;

int TrackAsset_GetTimeRangeHash_Hook(void* self, const MethodInfo* method);
decltype(&TrackAsset_GetTimeRangeHash_Hook) TrackAsset_GetTimeRangeHash_Orig = nullptr;

// ==================== Auto Registration ====================
AutoHookMethod _regLiveSceneSetEvent{
    &_clsScenePresenter, "SetEvent", 0, LiveScenePresenter_SetEvent_Hook, &LiveScenePresenter_SetEvent_Orig
};

AutoHookMethod _regLivePause{&_clsLivePresenter, "Pause", 0, LivePresenter_Pause_Hook, &LivePresenter_Pause_Orig};

AutoHookMethod _regLiveUnPause{
    &_clsLivePresenter, "UnPause", 0, LivePresenter_UnPause_Hook, &LivePresenter_UnPause_Orig
};

AutoHookMethod _regLiveSetIsPause{
    &_clsLivePresenter, "SetIsPause", {"System.Boolean"}, LivePresenter_SetIsPause_Hook, &LivePresenter_SetIsPause_Orig
};

AutoHookMethod _regTrackAssetCalcHash{
    &_clsTrackAsset, "CalculateItemsHash", 0, TrackAsset_CalculateItemsHash_Hook, &TrackAsset_CalculateItemsHash_Orig
};

AutoHookMethod _regTrackAssetGetTimeRangeHash{
    &_clsTrackAsset, "GetTimeRangeHash", 0, TrackAsset_GetTimeRangeHash_Hook, &TrackAsset_GetTimeRangeHash_Orig
};

// ==================== Implementation & Slices ====================

// -------------------- Live Presenter Discovery --------------------

void* GetLivePresenter() {
    if (void* scene = LifecycleState::GetLiveScenePresenter()) {
        if (void* presenter = _offLive.Ref<void>(scene)) {
            currentLivePresenter = presenter;
            return presenter;
        }
    }
    return currentLivePresenter;
}

void* GetLive3DPresenter() {
    void* presenter = GetLivePresenter();
    void* livePlayer = _offLivePresenterPlayer.Ref<void>(presenter);
    if (!livePlayer) {
        void* scene = LifecycleState::GetLiveScenePresenter();
        livePlayer = _offSceneLivePlayer.Ref<void>(scene);
    }
    return _off3DLive.Ref<void>(livePlayer);
}

bool IsCurrentLivePresenter(const void* self) {
    if (!self) return false;
    void* cur = GetLivePresenter();
    return cur ? (self == cur) : true;
}

bool IsLivePaused() {
    void* presenter = GetLivePresenter();
    void* model = _offLiveModel.Ref<void>(presenter);
    if (void* execData = _offExecutionData.Ref<void>(model)) {
        return _offIsPause.Read<bool>(execData);
    }
    return isPaused;
}

bool TryGetTimelineTimes(void* live3D, float& outCurrent, float& outDuration) {
    if (!live3D) return false;
    __try {
        outCurrent = _fnGetTimelineTime(live3D, nullptr);
        outDuration = _offDuration.Read<float>(live3D);
        return std::isfinite(outCurrent) && std::isfinite(outDuration) && outDuration >= 0.0f;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void ExecuteSeek(void* presenter, float target, const wchar_t* tag) {
    const bool wasPlaying = !isPaused;
    if (wasPlaying) {
        _fnPause(presenter, nullptr);
    }

    __try {
        _fnSeek(presenter, target, nullptr);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        log_write<true>(L"[playback] EXCEPTION caught during {}({:.2f}s)\n", tag, target);
    }

    if (wasPlaying) {
        _fnUnPause(presenter, nullptr);
    }
    endedSent = false;
    StateChanged.publish(false);
}

// -------------------- Presenter Hooks --------------------

// Campus.Live.LiveScenePresenter.SetEvent
void LiveScenePresenter_SetEvent_Hook(void* self, const MethodInfo* method) {
    LifecycleState::SetLiveScenePresenter(self);
    isPaused = false;
    endedSent = false;
    LiveScenePresenter_SetEvent_Orig(self, method);
}

// Campus.Live.LivePresenter.Pause
void LivePresenter_Pause_Hook(void* self, const MethodInfo* method) {
    if (IsCurrentLivePresenter(self)) {
        currentLivePresenter = self;
        isPaused = true;
        endedSent = false;
        StateChanged.publish(false);
    }
    LivePresenter_Pause_Orig(self, method);
}

// Campus.Live.LivePresenter.UnPause
void LivePresenter_UnPause_Hook(void* self, const MethodInfo* method) {
    if (IsCurrentLivePresenter(self)) {
        currentLivePresenter = self;
        isPaused = false;
        endedSent = false;
        StateChanged.publish(false);
    }
    LivePresenter_UnPause_Orig(self, method);
}

// Campus.Live.LivePresenter.SetIsPause
void LivePresenter_SetIsPause_Hook(void* self, bool isPauseVal, const MethodInfo* method) {
    if (IsCurrentLivePresenter(self)) {
        currentLivePresenter = self;
        isPaused = isPauseVal;
        if (!isPauseVal) endedSent = false;
        StateChanged.publish(false);
    }
    LivePresenter_SetIsPause_Orig(self, isPauseVal, method);
}

// UnityEngine.Timeline.TrackAsset.CalculateItemsHash
int TrackAsset_CalculateItemsHash_Hook(void* self, const MethodInfo* method) {
    if (!self) return 0;
    __try {
        return TrackAsset_CalculateItemsHash_Orig(self, method);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        log_write<true>(L"[playback] Suppressed Access Violation in TrackAsset.CalculateItemsHash\n");
        return 0;
    }
}

// UnityEngine.Timeline.TrackAsset.GetTimeRangeHash
int TrackAsset_GetTimeRangeHash_Hook(void* self, const MethodInfo* method) {
    if (!self) return 0;
    __try {
        return TrackAsset_GetTimeRangeHash_Orig(self, method);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        log_write<true>(L"[playback] Suppressed Access Violation in TrackAsset.GetTimeRangeHash\n");
        return 0;
    }
}

// -------------------- Hotkeys & Scene Reset --------------------

AutoInit _initPlaybackCore{[] {
    HookEngine::KeyDown.subscribe([](const KeyEvent& e) {
        if (e.isRepeat || !Config::enabled) return;
        // Recording locks the timeline, so playback shortcuts are inert.
        if (LifecycleState::IsRecordingOrPending()) return;
        if (e.key == VK_RETURN) {
            TogglePause();
        } else if (e.key == VK_OEM_COMMA) {
            SeekBackward();
        } else if (e.key == VK_OEM_PERIOD) {
            SeekForward();
        }
    });

    static bool lastIsLive = false;
    LifecycleState::SceneChanged.subscribe([](bool isLive, bool) {
        if (isLive == lastIsLive) return;
        lastIsLive = isLive;
        if (!isLive) {
            currentLivePresenter = nullptr;
            isPaused = false;
            endedSent = false;
        }
    });
}};

} // namespace

// ==================== Public API ====================

void* GetCurrentPresenter() {
    return GetLivePresenter();
}

TimelineSnapshot QueryTimeline(bool checkEndTransition) {
    TimelineSnapshot snap;
    void* live3D = GetLive3DPresenter();
    if (!live3D) return snap;

    snap.hasPresenter = true;
    float current = 0.0f;
    float duration = 0.0f;
    if (!TryGetTimelineTimes(live3D, current, duration)) return snap;

    isPaused = IsLivePaused();
    snap.validTimes = true;
    snap.paused = isPaused;
    snap.duration = static_cast<double>(duration);
    snap.currentTime = std::clamp(static_cast<double>(current), 0.0, snap.duration);

    if (checkEndTransition && duration > 0.0f && current >= duration && !isPaused && !endedSent) {
        endedSent = true;
        snap.ended = true;
    }
    return snap;
}

void Play() {
    void* presenter = GetLivePresenter();
    if (!presenter) return;

    __try {
        _fnUnPause(presenter, nullptr);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        log_write<true>(L"[playback] EXCEPTION caught in PlayLive\n");
    }
    isPaused = false;
    endedSent = false;
    StateChanged.publish(false);
}

void Pause() {
    void* presenter = GetLivePresenter();
    if (!presenter) return;

    __try {
        _fnPause(presenter, nullptr);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        log_write<true>(L"[playback] EXCEPTION caught in PauseLive\n");
    }
    isPaused = true;
    StateChanged.publish(false);
}

void TogglePause() {
    if (IsLivePaused()) {
        Play();
    } else {
        Pause();
    }
}

void Seek(double seconds) {
    void* presenter = GetLivePresenter();
    void* live3D = GetLive3DPresenter();
    if (!presenter || !live3D || !std::isfinite(seconds)) return;

    float current = 0.0f;
    float duration = 0.0f;
    if (!TryGetTimelineTimes(live3D, current, duration) || duration <= 0.0f) return;

    const float maxSafeTime = std::max(0.0f, duration - 0.5f);
    const float target = std::clamp(static_cast<float>(seconds), 0.0f, maxSafeTime);
    ExecuteSeek(presenter, target, L"Seek");
}

void SeekBackward() {
    void* presenter = GetLivePresenter();
    void* live3D = GetLive3DPresenter();
    if (!presenter || !live3D) return;

    const float step = stepSeconds.load(std::memory_order_relaxed);
    float current = 0.0f;
    float duration = 0.0f;
    if (!TryGetTimelineTimes(live3D, current, duration)) return;
    const float target = std::max(current - step, 0.0f);
    if (target >= current) return;

    ExecuteSeek(presenter, target, L"SeekBackward");
}

void SeekForward() {
    void* presenter = GetLivePresenter();
    void* live3D = GetLive3DPresenter();
    if (!presenter || !live3D) return;

    const float step = stepSeconds.load(std::memory_order_relaxed);
    float current = 0.0f;
    float duration = 0.0f;
    if (!TryGetTimelineTimes(live3D, current, duration) || duration <= 0.0f) return;

    const float maxSafeTime = std::max(0.0f, duration - 0.5f);
    const float target = std::min(current + step, maxSafeTime);
    if (target <= current) return;

    ExecuteSeek(presenter, target, L"SeekForward");
}

void SetSkipSeconds(float seconds) {
    stepSeconds.store(std::clamp(seconds, 0.01f, 300.0f), std::memory_order_relaxed);
}

float GetSkipSeconds() {
    return stepSeconds.load(std::memory_order_relaxed);
}

} // namespace Live::Playback
