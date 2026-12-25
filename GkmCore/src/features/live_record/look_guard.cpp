/**
 * @file look_guard.cpp
 * @brief Temporary Live presentation override (expand mode, resolution, sweat) during recording.
 *
 * Key Mechanisms:
 * - Scoped Snapshot: Captures pre-recording expand mode, supersample ratio, and sweat level
 *   without persisting to config, restoring all values on stop or abort.
 * - Short-Edge Priority: Pins VLSRP temporary short edge when requested, superseding ratio mode.
 */

#include "features/live_record/look_guard.hpp"

#include "core/config/main.hpp"
#include "core/util/log.hpp"
#include "features/live/sweat.hpp"
#include "recorder/common/record_limits.hpp"
#include "render/coordinator.hpp"
#include "render/vlsrp.hpp"
#include "state/lifecycle_state.hpp"

#include <cmath>

namespace LiveRecord {
namespace {

constexpr bool kLog = true;
constexpr float kSupersampleEpsilon = 0.001f;

bool ExpandApplied(Render::LiveExpandMode mode) {
    return Config::LiveExpandMode == mode;
}

} // namespace

bool LookGuard::Apply(const record_ipc::LookOptions& options) {
    Restore();

    Render::LiveExpandMode targetExpand{};
    const bool wantExpand = Config::TryConvertToEnum(options.expandMode, targetExpand);
    const bool wantTarget = options.targetShortEdge >= record::kLiveTargetShortEdgeMin &&
                            options.targetShortEdge <= record::kLiveTargetShortEdgeMax;
    const bool wantSupersample = !wantTarget && options.supersample >= 1.0f;
    Live::Sweat::Mode targetSweat{};
    const bool wantSweat = Config::TryConvertToEnum(options.sweatLevel, targetSweat);
    if (!wantExpand && !wantTarget && !wantSupersample && !wantSweat) return true;

    if (wantTarget && options.supersample >= 1.0f) {
        log_write<kLog>(L"[record] look override: target short edge {} wins over supersample {:.2f}x\n",
                        options.targetShortEdge, options.supersample);
    }

    Snapshot snapshot;
    snapshot.expandMode = Config::LiveExpandMode;
    snapshot.supersample = Config::liveSupersampleRatio;
    snapshot.sweatLevel = Live::Sweat::GetMode();

    if (wantTarget) {
        Render::VLSRP::SetTemporaryTargetShortEdge(options.targetShortEdge);
    }

    // Update supersample before SetLiveExpandMode so its RT rebuild picks up both changes.
    bool ssChanged = false;
    if (wantSupersample &&
        std::abs(Config::liveSupersampleRatio - options.supersample) > kSupersampleEpsilon) {
        Render::SetLiveSupersample(options.supersample, /*saveConfig=*/false, /*rebuildRt=*/false);
        ssChanged = true;
    }

    bool expandChanged = false;
    if (wantExpand && !ExpandApplied(targetExpand)) {
        Render::SetLiveExpandMode(targetExpand, false);
        expandChanged = true;
    }

    snapshot.needsRebuild = wantTarget || expandChanged || ssChanged;

    // SetLiveExpandMode already rebuilds the render target when expand changed.
    if ((wantTarget || ssChanged) && !expandChanged && !Render::VLSRP::UpdateRenderTarget()) {
        snapshot.valid = true;
        snapshot_ = snapshot;
        Restore();
        return false;
    }

    bool sweatChanged = false;
    if (wantSweat && Live::Sweat::GetMode() != targetSweat) {
        Live::Sweat::SetMode(targetSweat, /*save=*/false);
        sweatChanged = true;
    }

    if (!snapshot.needsRebuild && !sweatChanged) return true;
    snapshot.valid = true;
    snapshot_ = snapshot;
    return true;
}

void LookGuard::Restore() {
    if (!snapshot_.valid) return;

    Render::VLSRP::ClearTemporaryTargetShortEdge();
    const bool ssChanged =
        std::abs(Config::liveSupersampleRatio - snapshot_.supersample) > kSupersampleEpsilon;
    Render::SetLiveSupersample(snapshot_.supersample, /*saveConfig=*/false, /*rebuildRt=*/false);

    const bool expandChanged = !ExpandApplied(snapshot_.expandMode);
    if (expandChanged) {
        Render::SetLiveExpandMode(snapshot_.expandMode, false);
    } else if ((snapshot_.needsRebuild || ssChanged) && LifecycleState::IsLiveActive()) {
        Render::VLSRP::UpdateRenderTarget();
    }

    if (Live::Sweat::GetMode() != snapshot_.sweatLevel) {
        Live::Sweat::SetMode(snapshot_.sweatLevel, /*save=*/false);
    }

    snapshot_ = {};
}

} // namespace LiveRecord
