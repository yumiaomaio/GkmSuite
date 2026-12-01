/**
 * @file time_lock.cpp
 * @brief Deterministic fixed-step time lock for offline Live video recording.
 *
 * Key Mechanisms:
 * - Engine Step Lock: Drives UnityEngine.Time.captureDeltaTime at 1 / recordingFps so frame
 *   advancement decouples from wall-clock render speed.
 * - Scene-Wide Director Lock: Switches active and inactive PlayableDirectors from DSPClock or
 *   UnscaledGameTime to GameTime while preserving Manual directors, and guards late Play()/mode
 *   writes via IL2CPP hooks.
 * - Stage Video Track Sync: Enables built-in IsRecording flags on CampusTimelineCriVideoPlayer
 *   and CampusVideoPlayerTrackBehaviour during capture so stage screen videos step with Timeline.
 */

#include "features/live_record/time_lock.hpp"

#include "core/hook_registry.hpp"
#include "core/util/log.hpp"
#include "il2cpp/api.hpp"
#include "il2cpp/registry.hpp"
#include "il2cpp/types.hpp"
#include "il2cpp/unity/classes.hpp"
#include "il2cpp/unity/object.hpp"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace LiveRecord {
namespace {

// ==================== Constants & Types ====================

constexpr bool kLog = true;

constexpr int32_t kDirectorUpdateModeDSPClock         = 0;
constexpr int32_t kDirectorUpdateModeGameTime         = 1;
constexpr int32_t kDirectorUpdateModeUnscaledGameTime = 2;
constexpr int32_t kFindObjectsInactiveInclude         = 1;
constexpr int32_t kFindObjectsSortModeNone            = 0;

struct DirectorMode {
    void* target;
    int32_t mode;
};

struct RecordedFlag {
    void* target;
    bool value;
};

using CaptureSetFn_t        = void (*)(float seconds);
using CaptureGetFn_t        = float (*)();
using FindObjectsByTypeFn_t = void* (*)(void* typeObj, int32_t findObjectsInactive,
                                        int32_t sortMode, const MethodInfo* method);
using InstanceIntFn_t       = int32_t (*)(void* self, const MethodInfo* method);
using InstancePtrFn_t       = void* (*)(void* self, const MethodInfo* method);

// ==================== IL2CPP Metadata Reflection ====================

il2cpp::AutoClass _clsTimelineCtrl{"CampusLiveTimelineController", "Campus.Common.Live","campus-submodule.Runtime"};
il2cpp::AutoClass _clsVLTimeline{"VLTimelineController", "VL.Timeline", "vl-unity.Runtime"};
il2cpp::AutoClass _clsDirector{"PlayableDirector", "UnityEngine.Playables","UnityEngine.DirectorModule"};
il2cpp::AutoClass _clsCriPlayer{"CampusTimelineCriVideoPlayer", "Campus.Timeline","campus-submodule.Runtime"};
il2cpp::AutoClass _clsCriMixer{"CampusCriMixerBehaviour", "Campus.Timeline","campus-submodule.Runtime"};
il2cpp::AutoClass _clsVideoBehaviour{"CampusVideoPlayerTrackBehaviour", "Campus.Timeline","campus-submodule.Runtime"};

il2cpp::AutoField _offMaster{&_clsVLTimeline, "_master"};
il2cpp::AutoField _offDirectors{&_clsVLTimeline, "_directors"};
il2cpp::AutoField _offCachedPtr{&unity::classes::Object, "m_CachedPtr"};
il2cpp::AutoField _offCriIsRecording{&_clsCriPlayer, "IsRecording"};
il2cpp::AutoField _offCriMixerPlayer{&_clsCriMixer, "player"};
il2cpp::AutoField _offVideoIsRecording{&_clsVideoBehaviour, "IsRecording"};

il2cpp::AutoMethod<FindObjectsByTypeFn_t> _fnFindObjectsByType{
    &unity::classes::Object,
    "FindObjectsByType",
    {"System.Type", "UnityEngine.FindObjectsInactive", "UnityEngine.FindObjectsSortMode"},
    il2cpp::kStaticFlag
};
il2cpp::AutoMethod<InstancePtrFn_t>     _fnControlDirectors{&_clsTimelineCtrl, "get_ControlDirectors", 0};
il2cpp::AutoMethod<InstanceIntFn_t>     _fnDirectorUpdateMode{&_clsDirector, "get_timeUpdateMode", 0};

// Managed Time.captureDeltaTime setter is stripped; invoke engine icall directly.
il2cpp::AutoIcall<CaptureSetFn_t> _icallSetCaptureDelta{"UnityEngine.Time::set_captureDeltaTime"};
il2cpp::AutoIcall<CaptureGetFn_t> _icallGetCaptureDelta{"UnityEngine.Time::get_captureDeltaTime"};

// ==================== Internal State ====================

float timeLockStep  = 1.0f / static_cast<float>(kDefaultRecordFps);
bool timeLockActive = false;

std::vector<DirectorMode> savedDirectorModes;
std::vector<RecordedFlag> savedCriPlayers;
std::vector<RecordedFlag> savedVideoBehaviours;
std::vector<void*> directorScratch;

// ==================== Hook Declarations & Orig ====================

void PlayableDirector_SetTimeUpdateMode_Hook(void* self, int32_t value, const MethodInfo* method);
decltype(&PlayableDirector_SetTimeUpdateMode_Hook) PlayableDirector_SetTimeUpdateMode_Orig = nullptr;

void PlayableDirector_Play_Hook(void* self, const MethodInfo* method);
decltype(&PlayableDirector_Play_Hook) PlayableDirector_Play_Orig = nullptr;

void PlayableDirector_PlayAsset_Hook(void* self, void* asset, const MethodInfo* method);
decltype(&PlayableDirector_PlayAsset_Hook) PlayableDirector_PlayAsset_Orig = nullptr;

void CampusCriMixer_PrepareFrame_Hook(void* self, void* playable, void* info,
                                      const MethodInfo* method);
decltype(&CampusCriMixer_PrepareFrame_Hook) CampusCriMixer_PrepareFrame_Orig = nullptr;

void CampusVideoTrack_OnBehaviourPlay_Hook(void* self, void* playable, void* info, const MethodInfo* method);
decltype(&CampusVideoTrack_OnBehaviourPlay_Hook) CampusVideoTrack_OnBehaviourPlay_Orig = nullptr;

void CampusVideoTrack_PrepareFrame_Hook(void* self, void* playable, void* info, const MethodInfo* method);
decltype(&CampusVideoTrack_PrepareFrame_Hook) CampusVideoTrack_PrepareFrame_Orig = nullptr;

// ==================== Auto Registration ====================

AutoHookMethod _regSetDirectorMode{
    &_clsDirector, "set_timeUpdateMode", 1,
    PlayableDirector_SetTimeUpdateMode_Hook, &PlayableDirector_SetTimeUpdateMode_Orig
};

AutoHookMethod _regPlayDirector{
    &_clsDirector, "Play", 0,
    PlayableDirector_Play_Hook, &PlayableDirector_Play_Orig
};

AutoHookMethod _regPlayDirectorAsset{
    &_clsDirector, "Play", {"UnityEngine.Playables.PlayableAsset"},
    PlayableDirector_PlayAsset_Hook, &PlayableDirector_PlayAsset_Orig
};

AutoHookMethod _regCriMixerPrepareFrame{
    &_clsCriMixer, "PrepareFrame", 2,
    CampusCriMixer_PrepareFrame_Hook, &CampusCriMixer_PrepareFrame_Orig
};

AutoHookMethod _regVideoTrackPlay{
    &_clsVideoBehaviour, "OnBehaviourPlay", 2,
    CampusVideoTrack_OnBehaviourPlay_Hook, &CampusVideoTrack_OnBehaviourPlay_Orig
};

AutoHookMethod _regVideoTrackPrepareFrame{
    &_clsVideoBehaviour, "PrepareFrame", 2,
    CampusVideoTrack_PrepareFrame_Hook, &CampusVideoTrack_PrepareFrame_Orig
};

// ==================== Implementation & Slices ====================

// -------------------- Capture Delta Step --------------------

bool SetEngineCaptureDelta(float seconds) {
    _icallSetCaptureDelta(seconds > 0.0f ? seconds : 0.0f);
    return static_cast<bool>(_icallSetCaptureDelta);
}

bool VerifyEngineCaptureDelta(float expected) {
    if (!static_cast<bool>(_icallGetCaptureDelta)) {
        log_write<kLog>(L"[record] time lock: captureDelta getter unavailable, step not verified\n");
        return false;
    }
    const float actual = _icallGetCaptureDelta();
    constexpr float kEpsilon = 1e-4f;
    if (actual > 0.0f && std::abs(actual - expected) <= kEpsilon) {
        log_write<kLog>(L"[record] time lock: captureDelta verified {:.4f}s\n", actual);
        return true;
    }
    log_write<kLog>(L"[record] time lock: captureDelta read-back mismatch (got {:.4f}, expected "
                    L"{:.4f})\n",actual, expected);
    return false;
}

// -------------------- Object & Director Helpers --------------------

template <typename Entry>
Entry* FindByTarget(std::vector<Entry>& entries, void* target) {
    for (Entry& entry : entries) {
        if (entry.target == target) return &entry;
    }
    return nullptr;
}

bool ShouldLockDirectorMode(int32_t mode) {
    return mode == kDirectorUpdateModeDSPClock || mode == kDirectorUpdateModeUnscaledGameTime;
}

bool IsUnityObjectAlive(void* obj, const il2cpp::AutoClass* cls) {
    if (!obj || !unity::IsInstanceOf(obj, cls)) return false;
    return _offCachedPtr.offset < 0 || _offCachedPtr.Read<void*>(obj) != nullptr;
}

void AppendUnique(void* obj, std::vector<void*>& out) {
    if (obj && !std::ranges::contains(out, obj)) {
        out.push_back(obj);
    }
}

void CollectSceneObjects(const il2cpp::AutoClass& cls, std::vector<void*>& out) {
    if (!cls.klass) return;
    void* const typeObj = il2cpp::GetTypeObject(cls);
    if (!typeObj) return;

    void* const array = _fnFindObjectsByType(
        typeObj, kFindObjectsInactiveInclude,
        kFindObjectsSortModeNone, nullptr
    );
    if (!array) return;

    const int count = il2cpp::GetArrayLength(array);
    for (int i = 0; i < count; ++i) {
        AppendUnique(il2cpp::GetObjectArrayAt(array, i), out);
    }
}

void CollectDirectors(void* controller, std::vector<void*>& out) {
    CollectSceneObjects(_clsDirector, out);

    if (!controller) return;
    AppendUnique(_offMaster.Ref<void>(controller), out);

    if (void* const list = _offDirectors.Ref<void>(controller)) {
        const int count = il2cpp::GetListLength(list);
        for (int i = 0; i < count; ++i) AppendUnique(il2cpp::GetListAt(list, i), out);
    }

    if (void* const array = _fnControlDirectors(controller, nullptr)) {
        const int count = il2cpp::GetArrayLength(array);
        for (int i = 0; i < count; ++i) AppendUnique(il2cpp::GetObjectArrayAt(array, i), out);
    }
}

void SetDirectorModeRaw(void* director, int32_t mode) {
    PlayableDirector_SetTimeUpdateMode_Orig(director, mode, nullptr);
}

void EnsureDirectorGameTime(void* director, bool logNew) {
    if (!IsUnityObjectAlive(director, &_clsDirector)) return;

    const int32_t mode = _fnDirectorUpdateMode(director, nullptr);
    if (!FindByTarget(savedDirectorModes, director)) {
        savedDirectorModes.push_back({.target = director, .mode = mode});
    }
    if (ShouldLockDirectorMode(mode)) {
        SetDirectorModeRaw(director, kDirectorUpdateModeGameTime);
        if (logNew) {
            log_write<kLog>(L"[record] time lock: switched late director {} (mode {} -> {})\n",
                            director, mode, kDirectorUpdateModeGameTime);
        }
    }
}

void GuardDirectorPlay(void* self, const wchar_t* site) {
    if (!timeLockActive || !self) return;
    __try {
        EnsureDirectorGameTime(self, /*logNew=*/true);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        log_write<kLog>(L"[record] time lock: {} guard aborted (object released)\n", site);
    }
}

// -------------------- Video Track Flag Synchronization --------------------

void EnsureFlagRecording(std::vector<RecordedFlag>& saved, void* obj, const il2cpp::AutoClass* cls,
                         const il2cpp::AutoField& field, bool isUnityObj, const wchar_t* label) {
    if (!obj || field.offset < 0) return;
    if (isUnityObj ? !IsUnityObjectAlive(obj, cls) : !unity::IsInstanceOf(obj, cls)) return;

    const bool current = field.Read<bool>(obj);
    if (!FindByTarget(saved, obj)) {
        saved.push_back({obj, current});
        log_write<kLog>(L"[record] time lock: {} {} IsRecording={} -> true\n", label, obj,
                        current ? L"true" : L"false");
    }
    if (!current) {
        field.Write<bool>(obj, true);
    }
}

void EnsureVideoBehaviourRecording(void* self) {
    if (!timeLockActive || !self) return;
    __try {
        EnsureFlagRecording(savedVideoBehaviours, self, &_clsVideoBehaviour, _offVideoIsRecording,
                            /*isUnityObj=*/false, L"video track");
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        log_write<kLog>(L"[record] time lock: video track flag aborted\n");
    }
}

void SyncSceneCriPlayers() {
    directorScratch.clear();
    CollectSceneObjects(_clsCriPlayer, directorScratch);
    for (void* player : directorScratch) {
        EnsureFlagRecording(savedCriPlayers, player, &_clsCriPlayer, _offCriIsRecording,
                            /*isUnityObj=*/true, L"cri video");
    }
    directorScratch.clear();
}

// -------------------- Apply & Restore --------------------

// Isolate SEH per entry so a destroyed temporary director never aborts restoring remaining ones.
void RestoreOneDirectorMode(const DirectorMode& entry) {
    __try {
        if (!IsUnityObjectAlive(entry.target, &_clsDirector)) return;
        if (_fnDirectorUpdateMode(entry.target, nullptr) != entry.mode) {
            SetDirectorModeRaw(entry.target, entry.mode);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        log_write<kLog>(L"[record] time lock: skipped released director {} during restore\n",
                        entry.target);
    }
}

void RestoreOneFlag(const RecordedFlag& entry, const il2cpp::AutoClass* cls,
                    const il2cpp::AutoField& field, bool isUnityObj) {
    if (field.offset < 0) return;
    __try {
        if (isUnityObj ? !IsUnityObjectAlive(entry.target, cls)
                       : !unity::IsInstanceOf(entry.target, cls)) {
            return;
        }
        if (field.Read<bool>(entry.target) != entry.value) {
            field.Write<bool>(entry.target, entry.value);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        log_write<kLog>(L"[record] time lock: skipped released flag target {} during restore\n",
                        entry.target);
    }
}

void RestoreAllFlags(std::vector<RecordedFlag>& saved, const il2cpp::AutoClass* cls,
                     il2cpp::AutoField& field, bool isUnityObj) {
    for (const RecordedFlag& entry : saved) {
        RestoreOneFlag(entry, cls, field, isUnityObj);
    }
    saved.clear();
}

void RestoreManagedState() {
    for (const DirectorMode& entry : savedDirectorModes) {
        RestoreOneDirectorMode(entry);
    }
    savedDirectorModes.clear();
    RestoreAllFlags(savedCriPlayers, &_clsCriPlayer, _offCriIsRecording, true);
    RestoreAllFlags(savedVideoBehaviours, &_clsVideoBehaviour, _offVideoIsRecording, false);
}

bool ApplyManagedTimeLock(void* controller) {
    savedDirectorModes.clear();
    savedCriPlayers.clear();
    savedVideoBehaviours.clear();
    directorScratch.clear();

    __try {
        CollectDirectors(controller, directorScratch);
        for (void* director : directorScratch) {
            EnsureDirectorGameTime(director, /*logNew=*/false);
        }
        SyncSceneCriPlayers();
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        directorScratch.clear();
        log_write<kLog>(L"[record] time lock: director switch aborted (object already released)\n");
        return false;
    }
}

// -------------------- Hook Detours --------------------

// UnityEngine.Playables.PlayableDirector.set_timeUpdateMode
void PlayableDirector_SetTimeUpdateMode_Hook(void* self, int32_t value, const MethodInfo* method) {
    if (timeLockActive && self) {
        if (DirectorMode* const entry = FindByTarget(savedDirectorModes, self)) {
            entry->mode = value;
        } else {
            savedDirectorModes.push_back({.target = self, .mode = value});
        }
        if (ShouldLockDirectorMode(value)) {
            value = kDirectorUpdateModeGameTime;
        }
    }
    PlayableDirector_SetTimeUpdateMode_Orig(self, value, method);
}

// UnityEngine.Playables.PlayableDirector.Play
void PlayableDirector_Play_Hook(void* self, const MethodInfo* method) {
    GuardDirectorPlay(self, L"Play()");
    PlayableDirector_Play_Orig(self, method);
}

// UnityEngine.Playables.PlayableDirector.Play(PlayableAsset)
void PlayableDirector_PlayAsset_Hook(void* self, void* asset, const MethodInfo* method) {
    GuardDirectorPlay(self, L"Play(asset)");
    PlayableDirector_PlayAsset_Orig(self, asset, method);
}

// Campus.Timeline.CampusCriMixerBehaviour.PrepareFrame
void CampusCriMixer_PrepareFrame_Hook(void* self, void* playable, void* info,
                                      const MethodInfo* method) {
    if (timeLockActive && self && _offCriMixerPlayer.offset >= 0) {
        __try {
            if (void* const player = _offCriMixerPlayer.Ref<void>(self)) {
                EnsureFlagRecording(savedCriPlayers, player, &_clsCriPlayer, _offCriIsRecording,
                                    /*isUnityObj=*/true, L"cri video");
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            log_write<kLog>(L"[record] time lock: cri video flag aborted\n");
        }
    }
    CampusCriMixer_PrepareFrame_Orig(self, playable, info, method);
}

// Campus.Timeline.CampusVideoPlayerTrackBehaviour.OnBehaviourPlay
void CampusVideoTrack_OnBehaviourPlay_Hook(void* self, void* playable, void* info, const MethodInfo* method) {
    EnsureVideoBehaviourRecording(self);
    CampusVideoTrack_OnBehaviourPlay_Orig(self, playable, info, method);
}

// Campus.Timeline.CampusVideoPlayerTrackBehaviour.PrepareFrame
void CampusVideoTrack_PrepareFrame_Hook(void* self, void* playable, void* info, const MethodInfo* method) {
    EnsureVideoBehaviourRecording(self);
    CampusVideoTrack_PrepareFrame_Orig(self, playable, info, method);
}

} // namespace

// ==================== Public API ====================

bool ApplyTimeLock(void* timelineController) {
    if (timeLockActive) return true;

    if (!SetEngineCaptureDelta(timeLockStep)) {
        log_write<kLog>(L"[record] time lock: captureDeltaTime unavailable\n");
        return false;
    }
    // Observational only until get_captureDeltaTime ABI is verified on all targets.
    VerifyEngineCaptureDelta(timeLockStep);

    if (!ApplyManagedTimeLock(timelineController)) {
        if (!SetEngineCaptureDelta(0.0f)) {
            log_write<kLog>(L"[record] time lock: captureDelta rollback failed\n");
        }
        RestoreManagedState();
        log_write<kLog>(L"[record] time lock: captureDelta rolled back after director failure\n");
        return false;
    }

    timeLockActive = true;
    log_write<kLog>(L"[record] time lock ON: captureDelta step={:.4f}s directors={} criPlayers={}\n",
                    timeLockStep, static_cast<int>(savedDirectorModes.size()),
                    static_cast<int>(savedCriPlayers.size()));
    return true;
}

void ReleaseTimeLock(const wchar_t* reason) {
    if (!timeLockActive) return;

    timeLockActive = false;
    if (!SetEngineCaptureDelta(0.0f)) {
        log_write<kLog>(L"[record] time lock: captureDelta reset failed\n");
    }
    RestoreManagedState();
    log_write<kLog>(L"[record] time lock OFF ({})\n", reason);
}

void SetRecordingFps(int fps) {
    const int clamped = std::clamp(fps, kMinRecordFps, kMaxRecordFps);
    const float step = 1.0f / static_cast<float>(clamped);
    if (step == timeLockStep) return;
    timeLockStep = step;

    if (timeLockActive && !SetEngineCaptureDelta(step)) {
        log_write<kLog>(L"[record] time lock: captureDelta update failed\n");
    }
}

} // namespace LiveRecord
