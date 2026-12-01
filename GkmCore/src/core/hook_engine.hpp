#pragma once

#include "core/util/event.hpp"
#include <windows.h>

struct KeyEvent {
    WPARAM key;
    LPARAM keyInfo;
    bool isRepeat;
    bool ctrl;
    bool shift;
    bool alt;
};

namespace HookEngine {
    using ResizeSink = void (*)(int, int);
    using WindowAttachedSink = void (*)();
    using MessageFilter = bool (*)(UINT message, WPARAM wParam, LPARAM lParam);

    inline Event<void(const KeyEvent&)> KeyDown;
    inline Event<void()> WindowGeometryChanged;  // WM_MOVE / WM_SIZE / WM_DPICHANGED
    inline Event<void()> ConfigChanged;          // main thread
    inline Event<void(bool)> ShutdownRequested;  // arg: isProcessTerminate

    // Safe to call during CRT static init before Init().
    void SetResizeSink(ResizeSink fn);
    void AddWindowAttachedSink(WindowAttachedSink fn);

    // Register before FreezeEvents(). Returning true consumes the message and returns 0.
    void AddMessageFilter(MessageFilter fn);

    void Init();
    void Shutdown(bool isProcessTerminate = false);

    // Cross-thread: posts config reload to the main game thread.
    void NotifyConfigChanged();
}
