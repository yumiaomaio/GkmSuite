/**
 * @file controller.cpp
 * @brief Forced landscape window transition state machine and management.
 *
 * Key Mechanisms:
 * - Borderless Landscape Transition: Strips WS_CAPTION/WS_THICKFRAME and expands window
 *   to match the active monitor bounds.
 * - Window State Snapshot: Preserves pre-landscape styles and placement for clean restoration.
 * - Hook Coordination: Integrates with Window::Hooks to suppress black masks and bypass resolution clamping.
 */

#include "landscape/window/controller.hpp"
#include "landscape/window/hooks.hpp"
#include "landscape/window/snapshot.hpp"
#include "view/splash_screen.hpp"
#include "view/dialog/notify_dialog.hpp"
#include "core/config/main.hpp"
#include "core/hook_engine.hpp"
#include "core/hook_registry.hpp"
#include "core/util/log.hpp"
#include "core/util/lang.hpp"
#include "state/state_core.hpp"
#include "state/lifecycle_state.hpp"
#include "core/util/platform.hpp"

#include <windows.h>
#include <utility>

namespace Window {

namespace {

// ==================== Constants & Types ====================

constexpr bool kLog = true;

enum class FullScreenMode : int {
    Windowed = 0,
    FullScreenWindow = 1,
    ExclusiveFullScreen = 2,
    MaximizedWindow = 3,
};

using SetResolutionFS_t = void (*)(int width, int height, FullScreenMode fullscreenMode, const MethodInfo* method);

// ==================== IL2CPP Metadata Reflection ====================
il2cpp::AutoClass _clsScreen{"Screen", "UnityEngine", "UnityEngine.CoreModule"};
il2cpp::AutoMethod<SetResolutionFS_t> _fnSetResolutionFS{
    &_clsScreen, "SetResolution", {"System.Int32", "System.Int32", "UnityEngine.FullScreenMode"}, il2cpp::kStaticFlag
};

// ==================== Internal State ====================
SplashScreen splashScreen;
Snapshot snapshot;
bool active = false;

// ==================== Implementation & Slices ====================

// -------------------- Screen Resolution Helper --------------------

void SetResolutionRaw(int width, int height) {
    _fnSetResolutionFS(width, height, FullScreenMode::MaximizedWindow, nullptr);
}

// -------------------- Toggle Conditions & Layout Application --------------------

bool CanToggle() {
    if (!snapshot.has()) {
        log_write<kLog>(L"[wnd] No snapshot available.\n");
        NotifyDialog::ShowConfirm(
            Lang::Text::NoticeTitleSettings, Lang::Text::NoticeSettingsRestart, {}, RestartGame, Lang::Text::RestartNow,
            Lang::Text::Ok
        );
        return false;
    }
    if (!State::IsGameReady()) {
        log_write<kLog>(L"[wnd] F12 blocked: game not ready.\n");
        NotifyDialog::ShowNotice(Lang::Text::NoticeTitleNotReady, Lang::Text::NoticeEnterLobby, Lang::Text::Ok);
        return false;
    }

    if (!active) {
        // Needs a natural portrait state to restore to.
        if (snapshot.revalidate() == Snapshot::Validate::Blocked) {
            NotifyDialog::ShowConfirm(
                Lang::Text::NoticeTitleNotReady, Lang::Text::NoticeEnterPortraitScene, {}, RestartGame,
                Lang::Text::RestartNow, Lang::Text::Ok
            );
            return false;
        }
    }
    return true;
}

void ApplyForcedLayout() {
    RECT windowMonitorRect;
    if (!GetWindowMonitorRect(GetHWnd(), windowMonitorRect)) return;
    RectSize screenSize = GetRectSize(windowMonitorRect);

    Hooks::SetLayoutBounds(windowMonitorRect);
    Hooks::SetAspectRatio(static_cast<float>(screenSize.width), static_cast<float>(screenSize.height));

    SetWindowLongPtrW(GetHWnd(), GWL_STYLE, WS_POPUP | WS_VISIBLE);
    SetWindowPos(
        GetHWnd(), HWND_TOP, windowMonitorRect.left, windowMonitorRect.top, screenSize.width, screenSize.height,
        SWP_FRAMECHANGED | SWP_NOACTIVATE
    );

    active = true;
    SetResolutionRaw(screenSize.width, screenSize.height);
    Hooks::SetActive(active);

    log_write<kLog>(L"[wnd] Forced landscape applied: {}x{}\n", screenSize.width, screenSize.height);
}

void RestoreSnapshot() {
    float width = 8.875f;
    float height = 16.0f;
    if (LifecycleState::IsLiveActive()) std::swap(width, height);
    Hooks::SetAspectRatio(width, height);
    active = false;
    Hooks::SetActive(active);
    const RectSize client = snapshot.restore(LifecycleState::IsLiveActive());
    SetResolutionRaw(client.width, client.height);
}

void ShowLoading() {
    if (!Config::LoadingAnimEnabled) return;
    splashScreen.Start(GetHWnd(), RGB(253, 112, 0), Config::LoadingAnimDuration * 1000.0f);
}

// -------------------- Window Attach & F12 Toggle Subscription --------------------

// Registered during CRT static init so the initial portrait window snapshot is captured
// synchronously when HookEngine attaches to the game HWND.
const bool regWindowAttached = [] {
    HookEngine::AddWindowAttachedSink(Init);
    return true;
}();

AutoInit _subF12Toggle{[] {
    HookEngine::KeyDown.subscribe([](const KeyEvent& e) {
        if (e.key != VK_F12 || e.ctrl || e.isRepeat) return;

        if (!Config::enabled) {
            NotifyDialog::ShowNotice(
                Lang::Text::NoticeTitleSettings, Lang::Text::NoticeSettingsDisabled, Lang::Text::Ok
            );
            return;
        }

        static ULONGLONG lastToggleTick = 0;
        ULONGLONG now = GetTickCount64();
        if (now - lastToggleTick >= 300) {
            lastToggleTick = now;
            Toggle();
        }
    });

    HookEngine::ShutdownRequested.subscribe([](bool isProcessTerminate) {
        if (isProcessTerminate) {
            splashScreen.DetachForProcessExit();
        } else {
            splashScreen.Destroy();
        }
    });
}};

} // namespace

// ==================== Public API ====================

void Toggle() {
    splashScreen.Destroy();
    if (!CanToggle()) return;
    if (!snapshot.has()) return;

    ShowLoading();
    if (active) {
        RestoreSnapshot();
    } else {
        ApplyForcedLayout();
    }
}

void Init() {
    snapshot.capture();
}

bool IsActive() {
    return active;
}

} // namespace Window
