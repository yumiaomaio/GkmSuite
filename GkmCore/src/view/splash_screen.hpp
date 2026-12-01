#pragma once
#include <windows.h>
#include <thread>
#include <atomic>
#include <future>

class SplashScreen {
public:
    SplashScreen() = default;
    ~SplashScreen() { Destroy(); }

    bool Start(int x, int y, int w, int h, COLORREF accentColor, float durationMs = 2500.0f);
    bool Start(HWND hWnd, COLORREF accentColor, float durationMs = 2500.0f);
    void Destroy();
    void DetachForProcessExit();
    void BringToTop();
    bool IsActive() const { return m_thread.joinable(); }

private:
    struct State;
    std::thread m_thread;
    std::atomic<bool> m_killFlag{false};
    std::atomic<HWND> m_hwnd{nullptr};

    static LRESULT CALLBACK WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static void RenderFrame(State& s, COLORREF accentColor,
                            float progress, float globalOpacity,
                            float entranceScale, float entranceOpacity);
    void ThreadProc(int x, int y, int w, int h, COLORREF accentColor, float durationMs, std::promise<bool> readyPromise);

    SplashScreen(const SplashScreen&) = delete;
    SplashScreen& operator=(const SplashScreen&) = delete;
};
