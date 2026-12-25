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
 * - Stage Video Track Sync: Setting `Time.captureDeltaTime > 0` automatically drives
 *   `CampusRecorderHelper.IsRecording()` on current game builds so stage screen videos step
 *   with Timeline without mutating removed per-instance `IsRecording` fields.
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

il2cpp::AutoField _offMaster{&_clsVLTimeline, "_master"};
il2cpp::AutoField _offDirectors{&_clsVLTimeline, "_directors"};
il2cpp::AutoField _offCachedPtr{&unity::classes::Object, "m_CachedPtr"};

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
std::vector<void*> directorScratch;

// ==================== Hook Declarations & Orig ====================

void PlayableDirector_SetTimeUpdateMode_Hook(void* self, int32_t value, const MethodInfo* method);
decltype(&PlayableDirector_SetTimeUpdateMode_Hook) PlayableDirector_SetTimeUpdateMode_Orig = nullptr;

void PlayableDirector_Play_Hook(void* self, const MethodInfo* method);
decltype(&PlayableDirector_Play_Hook) PlayableDirector_Play_Orig = nullptr;

void PlayableDirector_PlayAsset_Hook(void* self, void* asset, const MethodInfo* method);
decltype(&PlayableDirector_PlayAsset_Hook) PlayableDirector_PlayAsset_Orig = nullptr;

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

// ==================== Implementation & Slices ====================

// -------------------- Capture Delta Step --------------------

bool SetEngineCaptureDelta(float seconds) {
    if (!static_cast<bool>(_icallSetCaptureDelta)) return false;
    _icallSetCaptureDelta(seconds > 0.0f ? seconds : 0.0f);
    return true;
}

bool VerifyEngineCaptureDelta(float expected) {
    if (!static_cast<bool>(_icallGetCaptureDelta)) {
        log_write<kLog>(L"[record] time lock: captureDelta getter unavailable, step not verified\n");
        return true;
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

void RestoreManagedState() {
    for (const DirectorMode& entry : savedDirectorModes) {
        RestoreOneDirectorMode(entry);
    }
    savedDirectorModes.clear();
}

bool ApplyManagedTimeLock(void* controller) {
    savedDirectorModes.clear();
    directorScratch.clear();

    __try {
        CollectDirectors(controller, directorScratch);
        for (void* director : directorScratch) {
            EnsureDirectorGameTime(director, /*logNew=*/false);
        }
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

} // namespace

// ==================== Public API ====================

bool ApplyTimeLock(void* timelineController) {
    if (timeLockActive) return true;

    if (!SetEngineCaptureDelta(timeLockStep)) {
        log_write<kLog>(L"[record] time lock: captureDeltaTime unavailable\n");
        return false;
    }
    if (!VerifyEngineCaptureDelta(timeLockStep)) {
        if (!SetEngineCaptureDelta(0.0f)) {
            log_write<kLog>(L"[record] time lock: captureDelta rollback failed\n");
        }
        log_write<kLog>(L"[record] time lock: aborted after captureDelta read-back mismatch\n");
        return false;
    }

    if (!ApplyManagedTimeLock(timelineController)) {
        if (!SetEngineCaptureDelta(0.0f)) {
            log_write<kLog>(L"[record] time lock: captureDelta rollback failed\n");
        }
        RestoreManagedState();
        log_write<kLog>(L"[record] time lock: captureDelta rolled back after director failure\n");
        return false;
    }

    timeLockActive = true;
    log_write<kLog>(L"[record] time lock ON: captureDelta step={:.4f}s directors={}\n",
                    timeLockStep, static_cast<int>(savedDirectorModes.size()));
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
