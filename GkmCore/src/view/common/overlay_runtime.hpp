#pragma once

#include "view/common/overlay_window.hpp"
#include "view/common/utils.hpp"

#include <windows.h>

#include <cstdint>
#include <functional>

namespace D2dUI::OverlayRuntime {

bool EnsureStarted();
bool IsShuttingDown();
bool HandleGameWindowMessage(UINT message, WPARAM wParam, LPARAM lParam);
void Shutdown(bool isProcessTerminate);

void PostTask(std::function<void()> task);
void PostMainThreadTask(std::function<void()> task);

void TrackWindow(DCompHudWindow* window);
void UntrackWindow(DCompHudWindow* window);

void StartTimer(UINT_PTR id, UINT intervalMs, std::function<void()> callback);
void StopTimer(UINT_PTR id);

// Lifecycle cleanup hooks: UI cleanup runs on UI thread on normal unload; terminate hook runs under Loader Lock.
void AddUIShutdownHook(std::function<void()> fn);
void AddProcessTerminateHook(std::function<void()> fn);

AccentTheme GetAccentTheme();
void SetAccentTheme(AccentTheme theme);
uint64_t SubscribeThemeChanged(std::function<void(AccentTheme)> fn);
void UnsubscribeThemeChanged(uint64_t token);

} // namespace D2dUI::OverlayRuntime
