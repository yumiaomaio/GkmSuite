#pragma once

#include "core/config/enums.hpp"

#include <string>

namespace LiveBarHost {

using Config::Enums::LiveExpandMode;
using Config::Enums::LiveHudStyle;
using Config::Enums::LiveSweatRemove;

struct State {
    bool playing = false;
    bool ended = false;
    bool recording = false;
    LiveExpandMode viewportMode = LiveExpandMode::Native;
    float nativeAspect = 2.35f;
    LiveSweatRemove sweatLevel = LiveSweatRemove::Off;
    int photoRatio = 0;
    int photoFitMode = 0;
    int photoMaxRes = 0;
    LiveHudStyle style = LiveHudStyle::Compact;
    int sourceWidth = 0;
    int sourceHeight = 0;
    float supersample = 1.0f;
    float seekStep = 10.0f;
    float playbackRate = 1.0f;
    double currentTime = 0.0;
    double duration = 0.0;
    double recordingSeconds = 0.0;
    std::wstring musicTitle;
    std::wstring musicArtist;
};

void Open();
void Close();
void Toggle();
void Shutdown();
void PushState(const State& state);

bool IsOpen();
float BottomBandDip();

} // namespace LiveBarHost
