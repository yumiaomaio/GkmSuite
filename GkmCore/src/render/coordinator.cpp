/**
 * @file coordinator.cpp
 * @brief Central coordinator for 3D camera and rendering expansion events.
 *
 * Key Mechanisms:
 * - 3-Stage Pipeline Coordination: Toggling Live/ADV expansion coordinates 3D camera aspect/focal length,
 *   URP render target buffer resize (VLSRP), and downstream 2D UI/capture events.
 * - Scene Decoupling: Resets focal and aspect state on Live exit; bypasses expansion when native horizontal ADV is
 * active.
 * - Live Supersample Rebuild: Hot-reconstructs render targets when supersample ratios change at runtime.
 */

#include "render/coordinator.hpp"
#include "render/camera.hpp"
#include "render/vlsrp.hpp"
#include "landscape/layout/adv.hpp"
#include "state/state_core.hpp"
#include "state/lifecycle_state.hpp"
#include "core/config/main.hpp"
#include "core/hook_engine.hpp"
#include "core/hook_registry.hpp"
#include "core/util/lang.hpp"
#include "core/util/log.hpp"
#include "view/toast/toast_overlay.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <string>

namespace Render {

namespace {

// ==================== Constants & Types ====================
constexpr bool kLog = true;
constexpr float kAspect16_9 = 16.0f / 9.0f;
constexpr float kAspect21_9 = 2.35f;

// ==================== Internal State ====================
bool wasLive = false;
LiveExpandMode appliedLiveMode = LiveExpandMode::Native;
float lastLiveSS = 0.0f;
float lastRenderSS = 0.0f;

// ==================== Implementation & Slices ====================

// -------------------- Scene & Orientation Handlers --------------------

void ApplyCameraAspect(bool shouldExpand) {
    Camera::SetAspectEnabled(shouldExpand);
    if (shouldExpand) {
        Camera::ApplyAspect();
    } else {
        Camera::RestoreAspect(true);
    }
}

void OnSceneChange(bool isLive, bool isAdvPlaying) {
    const bool liveChanged = (wasLive != isLive);
    wasLive = isLive;

    if (liveChanged && !isLive) {
        Camera::ClearFocalCam();
        VLSRP::ResetLiveNativeAspect();
    }

    if (isLive) {
        const LiveExpandMode mode = Config::LiveExpandMode;
        const bool shouldLiveExpand = (mode != LiveExpandMode::Native);
        ApplyCameraAspect(shouldLiveExpand);
        appliedLiveMode = shouldLiveExpand ? mode : LiveExpandMode::Native;
    } else if (isAdvPlaying) {
        ApplyCameraAspect(ShouldExpandAdv());
    } else {
        ApplyCameraAspect(false);
        appliedLiveMode = LiveExpandMode::Native;
    }

    VLSRP::UpdateRenderTarget();
}

void SyncAdvExpansion(bool shouldExpand) {
    ApplyCameraAspect(shouldExpand);
    VLSRP::UpdateRenderTarget();
}

void OnOrientChange(State::Orient, State::Orient newOrient) {
    VLSRP::UpdateRenderTarget();
    if (newOrient != State::O_LANDSCAPE) {
        Camera::RestoreAspect(true);
    }
}

// -------------------- Lifecycle Subscriptions --------------------

AutoInit _subRenderLifecycle{[] {
    lastLiveSS = Config::liveSupersampleRatio;
    lastRenderSS = Config::renderSupersampleRatio;
    LifecycleState::SceneChanged.subscribe(OnSceneChange, 10);
    State::OrientChanged.subscribe(OnOrientChange, 10);
    Layout::Adv::Scene2DChanged.subscribe(
        [] {
            if (!LifecycleState::IsAdvActive() || LifecycleState::IsLiveActive()) return;
            const bool shouldExpandAdv = ShouldExpandAdv();
            if (Camera::IsAspectEnabled() != shouldExpandAdv) {
                SyncAdvExpansion(shouldExpandAdv);
            } else {
                VLSRP::UpdateRenderTarget();
            }
        },
        10
    );
    HookEngine::ConfigChanged.subscribe([] {
        const float curLiveSS = Config::liveSupersampleRatio;
        const float curRenderSS = Config::renderSupersampleRatio;
        const bool liveSsChanged = (std::abs(curLiveSS - lastLiveSS) > 0.001f);
        const bool renderSsChanged = (std::abs(curRenderSS - lastRenderSS) > 0.001f);
        const bool ssChanged = (liveSsChanged || renderSsChanged);
        lastLiveSS = curLiveSS;
        lastRenderSS = curRenderSS;

        bool expandHandled = false;
        const LiveExpandMode targetLiveMode = Config::LiveExpandMode;
        bool liveModeMatched =
            (appliedLiveMode == targetLiveMode &&
             Camera::IsAspectEnabled() == (targetLiveMode != LiveExpandMode::Native));
        if (LifecycleState::IsLiveActive() && !liveModeMatched) {
            SetLiveExpandMode(targetLiveMode, false);
            expandHandled = true;
        } else if (LifecycleState::IsAdvActive() && !LifecycleState::IsLiveActive()) {
            const bool shouldExpandAdv = ShouldExpandAdv();
            if (Camera::IsAspectEnabled() != shouldExpandAdv) {
                SyncAdvExpansion(shouldExpandAdv);
                expandHandled = true;
            }
        }

        if (ssChanged && !expandHandled) {
            log_write<kLog>(
                L"[render] Supersample ratio changed (live={:.2f}, render={:.2f}), rebuilding RT...\n", curLiveSS,
                curRenderSS
            );
            VLSRP::UpdateRenderTarget();
        }

        if (ssChanged && Config::enabled) {
            const bool zh = Lang::IsChinese();
            std::wstring msg;
            int w = 0;
            int h = 0;
            auto appendPart = [&](float ratio, const wchar_t* label) {
                if (!VLSRP::EstimateLandscapeSize(ratio, w, h)) return;
                if (!msg.empty()) msg += L" | ";
                msg += std::format(L"{} {}x{} ({:.3g}x)", label, w, h, ratio);
            };
            if (renderSsChanged) appendPart(curRenderSS, zh ? L"全局" : L"Global");
            if (liveSsChanged) appendPart(curLiveSS, L"Live");
            if (!msg.empty()) {
                const std::wstring prefix = zh ? L"横屏预估 " : L"Landscape est. ";
                GlobalToast::ShowWithTag(L"VLSRP", prefix + msg, GlobalToast::Tone::Neutral, 2000);
            }
        }
    });
}};

} // namespace

// ==================== Public API ====================

// -------------------- Live Expansion Control --------------------

float ResolveLiveAspectForMode(LiveExpandMode mode, float physAspect) {
    using enum LiveExpandMode;
    switch (mode) {
    case Fill:
        return (physAspect > 0.01f) ? physAspect : kAspect16_9;
    case Lock16_9:
        return kAspect16_9;
    case Lock21_9:
        return kAspect21_9;
    case Native:
        return VLSRP::GetLiveNativeAspect();
    }
    return VLSRP::GetLiveNativeAspect();
}

float GetCurrentLiveTargetAspect() {
    return ResolveLiveAspectForMode(Config::LiveExpandMode, State::GetPhysAspect());
}

ResolutionPolicy ResolveResolutionPolicy(float physAspect) {
    if (LifecycleState::IsLiveActive()) {
        using enum LiveExpandMode;
        const LiveExpandMode mode = Config::LiveExpandMode;
        const float targetAspect = ResolveLiveAspectForMode(mode, physAspect);
        const bool shouldExpand =
            (mode == Fill) || ((mode == Lock16_9 || mode == Lock21_9) && std::abs(physAspect - targetAspect) < 0.01f);
        return {
            .srcName = L"Live",
            .isLive = true,
            .supersampleRatio = std::max<float>(1.0f, Config::liveSupersampleRatio),
            .shouldExpand = shouldExpand,
            .targetAspect = targetAspect,
        };
    }

    const float renderSS = std::max<float>(1.0f, Config::renderSupersampleRatio);
    if (LifecycleState::IsAdvActive() && !LifecycleState::IsEmbeddedLiveActive()) {
        const bool shouldExpand = ShouldExpandAdv();
        // Match ADVAspectFitter.Aspect's native vertical bounds [1/2.35, 3/4] when unexpanded,
        // so portrait windows keep their native aspect instead of clamping up to 3:4.
        constexpr float kAdvVertMinAspect = 1.0f / kAspect21_9;
        constexpr float kAdvVertMaxAspect = 0.75f;
        const float nativeVertAspect = std::clamp(physAspect, kAdvVertMinAspect, kAdvVertMaxAspect);
        return {
            .srcName = L"ADV",
            .isLive = false,
            .supersampleRatio = renderSS,
            .shouldExpand = shouldExpand,
            .targetAspect = shouldExpand ? physAspect : nativeVertAspect,
        };
    }

    return {
        .srcName = L"other",
        .isLive = false,
        .supersampleRatio = renderSS,
        .shouldExpand = true,
        .targetAspect = physAspect,
    };
}

void SetLiveExpandMode(LiveExpandMode mode, bool saveConfig) {
    const int modeInt = static_cast<int>(mode);
    const bool enabled = (mode != LiveExpandMode::Native);

    const bool configMatched = (Config::LiveExpandMode == mode);
    const bool renderMatched = (appliedLiveMode == mode && Camera::IsAspectEnabled() == enabled);
    if (configMatched && renderMatched) {
        if (saveConfig) {
            Config::SaveConfig();
        }
        return;
    }

    Config::LiveExpandMode = mode;
    if (saveConfig) {
        Config::SaveConfig();
    }

    if (!LifecycleState::IsLiveActive()) {
        log_write<kLog>(L"[render] LiveExpandMode set to {} (outside live, will apply on next Live)\n", modeInt);
        return;
    }

    log_write<kLog>(L"[render] Hot-switching LiveExpandMode to {}...\n", modeInt);

    Camera::SyncLiveAspectAndFocal(enabled);
    appliedLiveMode = mode;

    VLSRP::UpdateRenderTarget();

    LiveExpandModeChanged.publish(mode);

    log_write<kLog>(L"[render] Hot-switch LiveExpandMode to {} complete.\n", modeInt);
}

void CycleLiveExpandMode() {
    using enum LiveExpandMode;
    LiveExpandMode next = Native;
    switch (Config::LiveExpandMode) {
    case Native:
        next = Fill;
        break;
    case Fill:
        next = Lock16_9;
        break;
    case Lock16_9:
        next = Lock21_9;
        break;
    case Lock21_9:
        next = Native;
        break;
    }
    SetLiveExpandMode(next, true);
}

// -------------------- ADV Expansion Control --------------------

bool ShouldExpandAdv() {
    if (LifecycleState::IsHorizontalAdvActive() || LifecycleState::IsHorizontalVideoActive()) return true;
    if (!Config::AdvExpand) return false;
    if (!Config::Adv2DExpand && Layout::Adv::Is2DScene()) return false;
    return true;
}

bool ShouldStretchVerticalAdv() {
    if (!LifecycleState::IsAdvActive() || LifecycleState::IsLiveActive()) return false;
    if (LifecycleState::IsHorizontalAdvActive() || LifecycleState::IsHorizontalVideoActive()) return false;
    if (State::GetOrient() == State::O_PORTRAIT || State::GetPhysAspect() <= 0.75f) return false;
    if (!Config::AdvExpand) return false;
    if (!Config::Adv2DExpand && Layout::Adv::Is2DScene()) return false;
    return true;
}

void SetAdvExpanded(bool enabled, bool saveConfig) {
    const bool configMatched = (Config::AdvExpand == enabled);
    Config::AdvExpand = enabled;
    const bool targetExpand = ShouldExpandAdv();
    const bool renderMatched = (Camera::IsAspectEnabled() == targetExpand);

    if (configMatched && renderMatched) {
        if (saveConfig) {
            Config::SaveConfig();
        }
        return;
    }

    if (saveConfig) {
        Config::SaveConfig();
    }

    if (!LifecycleState::IsAdvActive() || LifecycleState::IsLiveActive()) {
        log_write<kLog>(
            L"[render] AdvExpand set to {} (outside ADV, will apply on next ADV)\n", enabled ? L"ON" : L"OFF"
        );
        return;
    }

    if (LifecycleState::IsHorizontalAdvActive()) {
        log_write<kLog>(L"[render] AdvExpand skipped: native horizontal ADV active\n");
        return;
    }

    log_write<kLog>(
        L"[render] Hot-switching AdvExpand to {} (effective={})...\n", enabled ? L"ON" : L"OFF",
        targetExpand ? L"ON" : L"OFF"
    );

    SyncAdvExpansion(targetExpand);

    AdvExpandChanged.publish(enabled);

    log_write<kLog>(L"[render] Hot-switch AdvExpand to {} complete.\n", enabled ? L"ON" : L"OFF");
}

void ToggleAdvExpand() {
    SetAdvExpanded(!Config::AdvExpand, true);
}

} // namespace Render
