/**
 * @file coordinator.cpp
 * @brief Single-authority coordinator for viewport expansion, 3D camera/RT sync, and layout events.
 *
 * Key Mechanisms:
 * - 3-Stage Ordered Pipeline: Reconciles 3D camera aspect/focal length and URP render target
 *   (VLSRP) first, then publishes deduplicated LiveLayoutSync/AdvLayoutSync events to downstream
 *   2D layout and transition consumers.
 * - Unified Policy & Config Diff: Owns aspect/focal/resolution policies, F9 expand hotkeys, and
 *   tracks live/render supersample, ADV expand, and focal strength changes.
 * - Scene Decoupling: Resets focal/aspect state on Live or ADV exit; expands native horizontal ADV
 *   within ADVAspectFitter without overriding Game3DManager camera aspect.
 */

#include "render/coordinator.hpp"
#include "render/camera.hpp"
#include "render/vlsrp.hpp"
#include "state/adv_scene_probe.hpp"
#include "state/lifecycle_state.hpp"
#include "state/state_core.hpp"
#include "core/config/main.hpp"
#include "core/hook_engine.hpp"
#include "core/hook_registry.hpp"
#include "core/util/lang.hpp"
#include "core/util/log.hpp"
#include "view/toast/toast_overlay.hpp"

#include <windows.h>
#include <algorithm>
#include <cmath>
#include <format>
#include <string>

namespace Render {

namespace {

// ==================== Constants & Types ====================
constexpr bool kLog = true;

// ==================== Internal State ====================
bool wasLive = false;
bool wasAdv = false;
LiveExpandMode appliedLiveMode = LiveExpandMode::Native;
float lastLiveSS = 0.0f;
float lastRenderSS = 0.0f;
bool lastAdvExpand = false;
bool lastAdv2DExpand = false;
float lastLiveFocalStrength = 1.0f;

// ==================== Implementation & Slices ====================

// -------------------- Policy & Helper Routines --------------------

bool IsLandscapeViewport() {
    return State::GetOrient() != State::O_PORTRAIT && State::GetPhysAspect() > 1.0f;
}

LiveExpandMode EffectiveLiveMode(LiveExpandMode mode, bool isLandscape) {
    return isLandscape ? mode : LiveExpandMode::Native;
}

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

bool ShouldExpandHorizontalAdv(float physAspect) {
    return LifecycleState::IsHorizontalAdvActive() && !LifecycleState::IsHorizontalVideoActive() &&
           !LifecycleState::IsLiveActive() && Config::AdvExpand && physAspect >= 1.0f;
}

void ApplyCameraAspect(bool shouldExpand) {
    Camera::SetAspectEnabled(shouldExpand);
    if (shouldExpand) {
        Camera::ApplyAspect();
    } else {
        Camera::RestoreAspect();
    }
}

void SyncVerticalAdvExpansion(bool shouldExpand) {
    ApplyCameraAspect(shouldExpand);
    VLSRP::UpdateRenderTarget();
}

// -------------------- Scene & Orientation Handlers --------------------

void OnSceneChange(bool isLive, bool isAdvPlaying) {
    const bool liveChanged = (wasLive != isLive);
    const bool advChanged = (wasAdv != isAdvPlaying);
    wasLive = isLive;
    wasAdv = isAdvPlaying;

    if (liveChanged && !isLive) {
        Camera::ClearFocalCam();
        VLSRP::ResetLiveNativeAspect();
    } else if (advChanged && !isAdvPlaying) {
        Camera::ClearFocalCam();
    }

    const bool isLandscape = IsLandscapeViewport();
    if (isLive) {
        const LiveExpandMode effectiveMode = EffectiveLiveMode(Config::LiveExpandMode, isLandscape);
        const bool shouldLiveExpand = (effectiveMode != LiveExpandMode::Native);
        ApplyCameraAspect(shouldLiveExpand);
        appliedLiveMode = effectiveMode;
        Camera::RefreshFocalLen();
    } else if (isAdvPlaying) {
        ApplyCameraAspect(ShouldExpandVerticalAdv() && isLandscape);
        Camera::RefreshFocalLen();
    } else {
        ApplyCameraAspect(false);
        appliedLiveMode = LiveExpandMode::Native;
    }

    VLSRP::UpdateRenderTarget();

    if (liveChanged && !isLive) {
        LiveLayoutSync.publish(LiveSyncAction::Restore);
    }

    if (isLive) {
        AdvLayoutSync.publish(AdvSyncAction::RestoreKeepState);
        LiveLayoutSync.publish(
            appliedLiveMode != LiveExpandMode::Native ? LiveSyncAction::Apply : LiveSyncAction::Restore
        );
    } else if (!isAdvPlaying) {
        AdvLayoutSync.publish(AdvSyncAction::RestoreAndClear);
        LiveLayoutSync.publish(LiveSyncAction::Restore);
    } else {
        AdvLayoutSync.publish(
            (Config::AdvExpand && isLandscape) ? AdvSyncAction::Apply : AdvSyncAction::RestoreKeepState
        );
    }
}

void OnOrientChange(State::Orient, State::Orient newOrient) {
    if (newOrient != State::O_LANDSCAPE) {
        ApplyCameraAspect(false);
        appliedLiveMode = LiveExpandMode::Native;
        Camera::RefreshFocalLen();
        VLSRP::UpdateRenderTarget();
        AdvLayoutSync.publish(AdvSyncAction::RestoreAndClear);
        LiveLayoutSync.publish(LiveSyncAction::Restore);
        return;
    }

    if (LifecycleState::IsLiveActive()) {
        const LiveExpandMode mode = Config::LiveExpandMode;
        const bool shouldExpand = (mode != LiveExpandMode::Native);
        ApplyCameraAspect(shouldExpand);
        appliedLiveMode = mode;
        Camera::RefreshFocalLen();
        VLSRP::UpdateRenderTarget();
        LiveLayoutSync.publish(shouldExpand ? LiveSyncAction::Apply : LiveSyncAction::Restore);
    } else if (LifecycleState::IsAdvActive()) {
        ApplyCameraAspect(ShouldExpandVerticalAdv());
        if (LifecycleState::IsHorizontalAdvActive() && !LifecycleState::IsHorizontalVideoActive()) {
            Camera::RefreshFocalLen();
        }
        VLSRP::UpdateRenderTarget();
        if (Config::AdvExpand) {
            AdvLayoutSync.publish(AdvSyncAction::Apply);
        }
    } else {
        VLSRP::UpdateRenderTarget();
    }
}

void OnScene2DChanged() {
    if (!LifecycleState::IsAdvActive() || LifecycleState::IsLiveActive() || LifecycleState::IsHorizontalAdvActive()) {
        return;
    }
    const bool shouldExpand = ShouldExpandVerticalAdv() && IsLandscapeViewport();
    if (Camera::IsAspectEnabled() != shouldExpand) {
        SyncVerticalAdvExpansion(shouldExpand);
    } else {
        VLSRP::UpdateRenderTarget();
    }
    if (Config::AdvExpand) {
        AdvLayoutSync.publish(shouldExpand ? AdvSyncAction::Apply : AdvSyncAction::RestoreAndClear);
    }
}

void ShowSupersampleToast(bool renderSsChanged, float curRenderSS, bool liveSsChanged, float curLiveSS) {
    const bool zh = Lang::IsChinese();
    std::wstring msg;
    auto appendPart = [&](float ratio, const wchar_t* label) {
        const auto est = VLSRP::EstimateLandscapeSize(ratio);
        if (!est) return;
        if (!msg.empty()) msg += L" | ";
        msg += std::format(L"{} {}x{} ({:.3g}x)", label, est->width, est->height, ratio);
    };
    if (renderSsChanged) appendPart(curRenderSS, zh ? L"全局" : L"Global");
    if (liveSsChanged) appendPart(curLiveSS, L"Live");
    if (!msg.empty()) {
        const std::wstring prefix = zh ? L"横屏预估 " : L"Landscape est. ";
        GlobalToast::ShowWithTag(L"VLSRP", prefix + msg, GlobalToast::Tone::Neutral, 2000);
    }
}

void OnConfigChanged() {
    const float curLiveSS = Config::liveSupersampleRatio;
    const float curRenderSS = Config::renderSupersampleRatio;
    const bool curAdvExpand = Config::AdvExpand;
    const bool curAdv2DExpand = Config::Adv2DExpand;
    const float curFocalStrength = Config::LiveFocalStrength;

    const bool liveSsChanged = (std::abs(curLiveSS - lastLiveSS) > 0.001f);
    const bool renderSsChanged = (std::abs(curRenderSS - lastRenderSS) > 0.001f);
    const bool advExpandChanged = (curAdvExpand != lastAdvExpand);
    const bool adv2DExpandChanged = (curAdv2DExpand != lastAdv2DExpand);
    const bool focalStrengthChanged = (std::abs(curFocalStrength - lastLiveFocalStrength) > 0.001f);
    const bool ssChanged = (liveSsChanged || renderSsChanged);

    lastLiveSS = curLiveSS;
    lastRenderSS = curRenderSS;
    lastAdvExpand = curAdvExpand;
    lastAdv2DExpand = curAdv2DExpand;
    lastLiveFocalStrength = curFocalStrength;

    bool expandHandled = false;
    const bool isLandscape = IsLandscapeViewport();
    const LiveExpandMode targetLiveMode = Config::LiveExpandMode;
    const LiveExpandMode effectiveLiveMode = EffectiveLiveMode(targetLiveMode, isLandscape);
    const bool liveModeMatched =
        (appliedLiveMode == effectiveLiveMode &&
         Camera::IsAspectEnabled() == (effectiveLiveMode != LiveExpandMode::Native));

    if (LifecycleState::IsLiveActive()) {
        if (!liveModeMatched) {
            SetLiveExpandMode(targetLiveMode, false);
            expandHandled = true;
        } else if (focalStrengthChanged) {
            Camera::RefreshFocalLen();
        }
    } else if (LifecycleState::IsAdvActive()) {
        if (LifecycleState::IsHorizontalAdvActive() && !LifecycleState::IsHorizontalVideoActive()) {
            if (advExpandChanged) {
                VLSRP::UpdateRenderTarget();
                Camera::RefreshFocalLen();
                AdvLayoutSync.publish(curAdvExpand ? AdvSyncAction::Apply : AdvSyncAction::RestoreKeepState);
                expandHandled = true;
            }
        } else if (advExpandChanged || adv2DExpandChanged) {
            const bool shouldExpand = ShouldExpandVerticalAdv() && isLandscape;
            if (Camera::IsAspectEnabled() != shouldExpand) {
                SyncVerticalAdvExpansion(shouldExpand);
                expandHandled = true;
            }
            const AdvSyncAction action = shouldExpand
                ? AdvSyncAction::Apply
                : (curAdvExpand ? AdvSyncAction::RestoreAndClear : AdvSyncAction::RestoreKeepState);
            AdvLayoutSync.publish(action);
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
        ShowSupersampleToast(renderSsChanged, curRenderSS, liveSsChanged, curLiveSS);
    }
}

void ToggleAdvExpandWithToast() {
    ToggleAdvExpand();

    const bool expanded = Config::AdvExpand;
    GlobalToast::ShowWithTag(
        L"ADV",
        Lang::IsChinese() ? (expanded ? L"横屏铺满" : L"原始比例")
                          : (expanded ? L"Widescreen Fill" : L"Original Aspect"),
        expanded ? GlobalToast::Tone::Success : GlobalToast::Tone::Neutral, 1400
    );
}

// -------------------- Lifecycle & Hotkey Subscriptions --------------------

AutoInit _subRenderLifecycle{[] {
    lastLiveSS = Config::liveSupersampleRatio;
    lastRenderSS = Config::renderSupersampleRatio;
    lastAdvExpand = Config::AdvExpand;
    lastAdv2DExpand = Config::Adv2DExpand;
    lastLiveFocalStrength = Config::LiveFocalStrength;

    LifecycleState::SceneChanged.subscribe(OnSceneChange, 10);
    State::OrientChanged.subscribe(OnOrientChange, 10);
    State::AdvScene::Scene2DChanged.subscribe(OnScene2DChanged, 10);
    HookEngine::ConfigChanged.subscribe(OnConfigChanged);
    HookEngine::KeyDown.subscribe([](const KeyEvent& e) {
        if (e.isRepeat || !Config::enabled) return;
        // Recording freezes the render target; expand changes would invalidate the capture.
        if (LifecycleState::IsRecordingOrPending()) return;
        if (e.key == VK_F9 && !e.ctrl && !e.shift && !e.alt) {
            if (LifecycleState::IsLiveActive()) {
                CycleLiveExpandMode();
            } else if (LifecycleState::IsAdvActive()) {
                ToggleAdvExpandWithToast();
            }
        }
    });
}};

} // namespace

// ==================== Public API ====================

// -------------------- Live Expansion & Supersample Control --------------------

float GetCurrentLiveTargetAspect() {
    const float physAspect = State::GetPhysAspect();
    return ResolveLiveAspectForMode(EffectiveLiveMode(Config::LiveExpandMode, IsLandscapeViewport()), physAspect);
}

float ResolveCameraTargetAspect() {
    return LifecycleState::IsLiveActive() ? GetCurrentLiveTargetAspect() : State::GetPhysAspect();
}

ResolutionPolicy ResolveResolutionPolicy(float physAspect) {
    if (LifecycleState::IsLiveActive()) {
        using enum LiveExpandMode;
        const LiveExpandMode mode = EffectiveLiveMode(Config::LiveExpandMode, physAspect > 1.0f);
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
        if (LifecycleState::IsHorizontalAdvActive() || LifecycleState::IsHorizontalVideoActive()) {
            const bool allowExpand = ShouldExpandHorizontalAdv(physAspect);
            // Match ADVAspectFitter's native horizontal bounds [16:9, 2.35] when unexpanded or playing 16:9 video.
            const float targetAspect = allowExpand ? physAspect : std::clamp(physAspect, kAspect16_9, kAspect21_9);
            return {
                .srcName = L"ADV-H",
                .isLive = false,
                .supersampleRatio = renderSS,
                .shouldExpand = allowExpand || std::abs(physAspect - targetAspect) < 0.01f,
                .targetAspect = targetAspect,
            };
        }

        const bool shouldExpand = ShouldExpandVerticalAdv() && physAspect > 1.0f;
        // Match ADVAspectFitter.Aspect's native vertical bounds [1/2.35, 3/4] when unexpanded,
        // so portrait windows keep their native aspect instead of clamping up to 3:4.
        constexpr float kAdvVertMinAspect = 1.0f / kAspect21_9;
        const float nativeVertAspect = std::clamp(physAspect, kAdvVertMinAspect, kAdvVertBaselineAspect);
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

FocalPolicy ResolveFocalPolicy(bool camHookEnabled) {
    if (LifecycleState::IsLiveActive() && camHookEnabled && Config::LiveFocalStrength > 0.001f) {
        const float targetAspect = GetCurrentLiveTargetAspect();
        if (targetAspect > 1.01f) {
            const float baseAspect = VLSRP::GetLiveNativeAspect();
            const float scale = 1.0f + (baseAspect / targetAspect - 1.0f) * Config::LiveFocalStrength;
            if (scale > 0.01f) {
                return {
                    .srcName = L"Live",
                    .scale = scale,
                    .baseAspect = baseAspect,
                    .targetAspect = targetAspect,
                };
            }
        }
    } else if (const float targetAspect = State::GetPhysAspect(); ShouldExpandHorizontalAdv(targetAspect)) {
        // Only widen hFOV when narrower than native 16:9 (e.g. 16:10) so left/right edges are not cropped.
        if (targetAspect < kAspect16_9 - 0.001f) {
            return {
                .srcName = L"ADV-H",
                .scale = kAspect16_9 / targetAspect,
                .baseAspect = kAspect16_9,
                .targetAspect = targetAspect,
            };
        }
    }
    return {};
}

void SetLiveExpandMode(LiveExpandMode mode, bool saveConfig) {
    const int modeInt = static_cast<int>(mode);
    const LiveExpandMode effectiveMode = EffectiveLiveMode(mode, IsLandscapeViewport());
    const bool enabled = (effectiveMode != LiveExpandMode::Native);

    const bool configMatched = (Config::LiveExpandMode == mode);
    const bool renderMatched = (appliedLiveMode == effectiveMode && Camera::IsAspectEnabled() == enabled);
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
    appliedLiveMode = effectiveMode;

    VLSRP::UpdateRenderTarget();

    LiveLayoutSync.publish(enabled ? LiveSyncAction::Apply : LiveSyncAction::Restore);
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

bool SetLiveSupersample(float ratio, bool saveConfig, bool rebuildRt) {
    Config::liveSupersampleRatio = ratio;
    lastLiveSS = ratio;
    if (saveConfig) {
        Config::SaveConfig();
    }
    if (!rebuildRt) return true;
    return VLSRP::UpdateRenderTarget();
}

// -------------------- ADV Expansion Control --------------------

bool ShouldExpandVerticalAdv() {
    if (LifecycleState::IsHorizontalAdvActive() || LifecycleState::IsHorizontalVideoActive()) return false;
    if (!Config::AdvExpand) return false;
    if (!Config::Adv2DExpand && State::AdvScene::Is2D()) return false;
    return true;
}

bool ShouldStretchVerticalAdv() {
    if (!LifecycleState::IsAdvActive() || LifecycleState::IsLiveActive()) return false;
    if (State::GetOrient() != State::O_LANDSCAPE || State::GetPhysAspect() <= kAdvVertBaselineAspect) return false;
    return ShouldExpandVerticalAdv();
}

void SetAdvExpanded(bool enabled, bool saveConfig) {
    const bool configMatched = (Config::AdvExpand == enabled);
    Config::AdvExpand = enabled;
    lastAdvExpand = enabled;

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
        if (LifecycleState::IsHorizontalVideoActive()) {
            log_write<kLog>(L"[render] AdvExpand skipped: horizontal video active\n");
            return;
        }
        if (configMatched) return;
        log_write<kLog>(L"[render] Hot-switching HorizontalAdv expand to {}...\n", enabled ? L"ON" : L"OFF");
        VLSRP::UpdateRenderTarget();
        Camera::RefreshFocalLen();
        AdvLayoutSync.publish(enabled ? AdvSyncAction::Apply : AdvSyncAction::RestoreKeepState);
        return;
    }

    const bool targetExpand = ShouldExpandVerticalAdv() && IsLandscapeViewport();
    if (configMatched && Camera::IsAspectEnabled() == targetExpand) return;

    log_write<kLog>(
        L"[render] Hot-switching AdvExpand to {} (effective={})...\n", enabled ? L"ON" : L"OFF",
        targetExpand ? L"ON" : L"OFF"
    );

    SyncVerticalAdvExpansion(targetExpand);
    AdvLayoutSync.publish(targetExpand ? AdvSyncAction::Apply : AdvSyncAction::RestoreKeepState);

    log_write<kLog>(L"[render] Hot-switch AdvExpand to {} complete.\n", enabled ? L"ON" : L"OFF");
}

void ToggleAdvExpand() {
    SetAdvExpanded(!Config::AdvExpand, true);
}

} // namespace Render
