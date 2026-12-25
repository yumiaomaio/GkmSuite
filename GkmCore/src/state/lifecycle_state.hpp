#pragma once

#include <atomic>
#include <cstdint>
#include <string_view>

#include "core/util/event.hpp"

class LifecycleState {
public:
    static inline Event<void(bool /*isLive*/, bool /*isAdv*/)> SceneChanged;
    static inline Event<void(bool /*recording*/)> RecordingChanged;
    static inline Event<void(void* /*advEngine*/)> AdvEnginePlayed;
    static inline Event<void(void* /*advEngine*/)> AdvEngineStopped;

    static bool IsLiveActive() { return liveActive.load(std::memory_order_acquire); }
    static bool IsStandaloneLiveActive() { return standaloneLiveActive; }
    static bool IsEmbeddedLiveActive() { return embeddedLiveActive; }
    static bool IsAdvActive() { return advActive; }
    static bool IsHorizontalAdvActive() { return horizontalAdvActive; }
    static bool IsHorizontalVideoActive() { return horizontalVideoActive; }
    static uint64_t GetAdvSession() { return advSession; }
    static void* GetAdvPresenter() { return advPresenter; }
    static uint64_t GetAdvPresenterSession() { return advPresenterSession; }
    static void* GetLiveScenePresenter() { return liveScenePresenter; }
    static bool IsRecordingOrPending() { return recordingOrPending.load(std::memory_order_acquire); }
    static double GetRecordingSeconds() {
        auto* const getter = recordingSecondsGetter.load(std::memory_order_acquire);
        return getter ? getter() : 0.0;
    }

    static void SetRecordingOrPending(bool active) { recordingOrPending.store(active, std::memory_order_release); }
    static void SetRecordingSecondsGetter(double (*fn)()) {
        recordingSecondsGetter.store(fn, std::memory_order_release);
    }

    static void EnterAdv(void* presenter, bool isHorizontal, std::wstring_view source);
    static void ExitAdv(void* presenter);
    static void EnterLive(void* presenter);
    static void ExitLive(void* presenter);

    static void SetAdvActive(bool active);
    static void NotifyAdvReplay();
    static void SetHorizontalVideoActive(bool active);
    static void BeginAdvSession(void* presenter, std::wstring_view source);
    static void SetAdvPresenter(void* presenter);
    static void ClearAdvPresenter(void* presenter);

    static void SetLiveScenePresenter(void* presenter);
    static void ClearLiveScenePresenter(void* presenter = nullptr);

    static void SetStandaloneLiveActive(bool active);
    static void SetEmbeddedLiveActive(bool active);

private:
    static void NotifyScene();
    static void UpdateLiveActive();

    static inline bool advActive = false;
    static inline std::atomic liveActive{false};
    static inline bool standaloneLiveActive = false;
    static inline bool embeddedLiveActive = false;
    static inline bool horizontalAdvActive = false;
    static inline bool horizontalVideoActive = false;
    static inline uint64_t advSession = 0;
    static inline void* advPresenter = nullptr;
    static inline uint64_t advPresenterSession = 0;
    static inline void* liveScenePresenter = nullptr;
    static inline std::atomic recordingOrPending{false};
    static inline std::atomic<double (*)()> recordingSecondsGetter{nullptr};
};
