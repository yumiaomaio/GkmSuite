#pragma once

#include "core/util/event.hpp"

#include <cstdint>

namespace Live::Playback {

enum class Command {
    Play,
    Pause,
    TogglePlay,
    Seek,
    Backward,
    Forward,
    CycleSweat,
    SetSweat,
    SetSupersample,
    SetPhotoConfig,
    CycleExpand,
    SetExpandMode,
};

struct TimelineSnapshot {
    bool hasPresenter = false;
    bool validTimes = false;
    bool paused = false;
    bool ended = false;
    double currentTime = 0.0;
    double duration = 0.0;
};

// WM_APP (0x8000) + 24 / 25
constexpr uint32_t kCommandMessage = 0x8000u + 24u;
constexpr uint32_t kPollMessage = 0x8000u + 25u;

inline Event<void(bool)> StateChanged;

void* GetCurrentPresenter();
TimelineSnapshot QueryTimeline(bool checkEndTransition = false);

void Play();
void Pause();
void TogglePause();
void Seek(double seconds);
void SeekBackward();
void SeekForward();

void PostCommand(Command command, double value = 0.0, int extra1 = 0, int extra2 = 0);
void RequestStatePoll();

void SetSkipSeconds(float seconds);
float GetSkipSeconds();

} // namespace Live::Playback
