/**
 * @file controller.cpp
 * @brief Live recording session state machine, frame submission loop, and runtime telemetry.
 *
 * Key Mechanisms:
 * - Four-Phase State Machine: Drives Idle -> WaitingForTarget -> Pending -> Recording on
 *   CampusLiveTimelineController.Update, coordinating LookGuard, HdrTarget, and TimeLock.
 * - Deterministic Frame Submission: Advances contentStep on each locked tick, guards against
 *   render-target replacement/resize and timeline discontinuities, and stops before end-fade.
 * - Lock-Protected Runtime Snapshots: Exposes versioned state/progress and encoder catalog
 *   snapshots for the IPC server.
 */

#include "features/live_record/controller.hpp"
#include "features/live_record/game_device.hpp"
#include "features/live_record/hdr_target.hpp"
#include "features/live_record/look_guard.hpp"
#include "features/live_record/scene_bridge.hpp"
#include "features/live_record/time_lock.hpp"

#define RECORD_LOG_NO_GLOBALS
#include "../../../packages/recorder/common/util/log.hpp"
#include "recorder/common/record_limits.hpp"
#include "recorder/ipc/engine_bridge.hpp"
#include "recorder/ipc/protocol.hpp"
#include "recorder/engine/session.hpp"

#include "core/hook_registry.hpp"
#include "core/util/log.hpp"
#include "features/live/playback.hpp"
#include "features/live/sweat.hpp"
#include "render/coordinator.hpp"
#include "render/vlsrp.hpp"
#include "state/lifecycle_state.hpp"
#include "state/state_core.hpp"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace LiveRecord {
namespace {

// ==================== Constants & Types ====================
constexpr bool kLog = true;

constexpr int kMaxConsecutiveFailures = 30;
// Stop before the end transition begins so the recording avoids fade/black frames.
constexpr double kEndMarginSeconds = 0.5;
constexpr double kJumpThresholdSeconds = 0.25;
constexpr double kRewindThresholdSeconds = 0.001;
constexpr double kStatsIntervalSeconds = 0.25;
constexpr double kLookRebuildTimeoutSeconds = 1.5;

enum class FrameOutcome {
    Appended,
    Rejected,
    Stopped,
};

enum class SessionState {
    Idle,
    WaitingForTarget,
    Pending,
    Recording,
};

struct RecordingSession {
    SessionState state = SessionState::Idle;
    uint64_t contentStep = 0;
    int consecutiveFailures = 0;
    double wallStart = 0.0;
    double lastStatsWall = 0.0;
    double lastTimeline = -1.0;
    double startTime = 0.0;
    int32_t width = 0;
    int32_t height = 0;
    int32_t fps = kDefaultRecordFps;
    record::StartParams settings;
    record_ipc::LiveOptions live;
    LookGuard look;
    double lookWaitStart = 0.0;
    int lookStableFrames = 0;
    void* lookNativeTexture = nullptr;
    int lookWidth = 0;
    int lookHeight = 0;
    void* renderTexture = nullptr;
    void* sourceTexture = nullptr;
    void* masterDirector = nullptr;
    double duration = -1.0;
    uint64_t hdrFirstValidFrame = 0;
    std::wstring path;
};

// ==================== IL2CPP Metadata Reflection ====================
il2cpp::AutoClass _clsTimelineCtrl{"CampusLiveTimelineController", "Campus.Common.Live", "campus-submodule.Runtime"};

// ==================== Internal State ====================
RecordingSession session;
record::Session recordSession;

std::atomic startRequested{0};
std::atomic stopRequested{0};

std::mutex pendingRequestMutex;
record_ipc::StartRequest pendingStartRequest;
bool hasPendingStartRequest = false;

std::mutex catalogMutex;
record_ipc::CatalogSpec catalogSnapshot;

std::mutex runtimeStateMutex;
RuntimeState runtimeState;
std::string runtimeError;
LookState lookState;
std::atomic<uint64_t> runtimeStateVersion{0};
std::atomic<uint64_t> runtimeProgressVersion{0};

std::atomic lookStateDirty{false};
// Defer by one Timeline tick so the snapshot reads after VLSRP swaps the render target.
std::atomic lookStateDefer{0};

// ==================== Hook Declarations & Orig ====================
void TimelineController_Update_Hook(void* self, const MethodInfo* method);
decltype(&TimelineController_Update_Hook) TimelineController_Update_Orig = nullptr;

// ==================== Auto Registration ====================
AutoHookMethod _regTimelineUpdate{
    &_clsTimelineCtrl, "Update", 0, TimelineController_Update_Hook, &TimelineController_Update_Orig
};

// ==================== Implementation & Slices ====================

// -------------------- Timing & State Helpers --------------------

constexpr const wchar_t* StateName(SessionState state) {
    switch (state) {
    case SessionState::Idle:
        return L"Idle";
    case SessionState::WaitingForTarget:
        return L"WaitingForTarget";
    case SessionState::Pending:
        return L"Pending";
    case SessionState::Recording:
        return L"Recording";
    }
    return L"?";
}

constexpr record_ipc::SessionPhase SnapshotPhase(SessionState state) {
    switch (state) {
    case SessionState::Idle:
        return record_ipc::SessionPhase::Idle;
    case SessionState::WaitingForTarget:
        return record_ipc::SessionPhase::WaitingTarget;
    case SessionState::Pending:
        return record_ipc::SessionPhase::OpeningEncoder;
    case SessionState::Recording:
        return record_ipc::SessionPhase::Recording;
    }
    return record_ipc::SessionPhase::Idle;
}

double NowSeconds() {
    static LARGE_INTEGER frequency{};
    static LARGE_INTEGER start{};
    if (!frequency.QuadPart) {
        QueryPerformanceFrequency(&frequency);
        QueryPerformanceCounter(&start);
    }
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    return static_cast<double>(now.QuadPart - start.QuadPart) / frequency.QuadPart;
}

int64_t PtsForStep(uint64_t step) {
    return static_cast<int64_t>(step) * 1'000'000'000LL / session.fps;
}

bool IsRecordingOrPending() {
    return session.state != SessionState::Idle;
}

double GetRecordingSeconds() {
    if (!IsRecordingOrPending()) return 0.0;
    return NowSeconds() - session.wallStart;
}

void MarkLookStateDirty() {
    lookStateDirty.store(true, std::memory_order_relaxed);
    lookStateDefer.store(1, std::memory_order_release);
}

void TransitionTo(SessionState next, const wchar_t* reason) {
    if (session.state == next) return;
    log_write<kLog>(L"[record] session {} -> {} ({})\n", StateName(session.state), StateName(next), reason);
    session.state = next;
    LifecycleState::SetRecordingOrPending(next != SessionState::Idle);
}

bool TakePendingStartRequest(record_ipc::StartRequest& out) {
    std::scoped_lock lock(pendingRequestMutex);
    if (!hasPendingStartRequest) return false;
    out = pendingStartRequest;
    hasPendingStartRequest = false;
    return true;
}

// -------------------- Runtime Telemetry & Catalog --------------------

void SetRuntimeError(std::string error) {
    std::scoped_lock lock(runtimeStateMutex);
    runtimeError = std::move(error);
}

RuntimeState BuildSessionSnapshotLocked() {
    RuntimeState state;
    state.recording = session.state == SessionState::Recording;
    state.pending = session.state == SessionState::Pending;
    state.phase = SnapshotPhase(session.state);
    state.live = LifecycleState::IsLiveActive();
    state.path = wstr_to_utf8(session.path);

    if (state.recording) {
        const record::SessionStats encode = recordSession.stats();
        const double wall = NowSeconds() - session.wallStart;
        const float gameNow = GetGameTime();
        const double content = session.startTime > 0.0
            ? std::max(0.0, static_cast<double>(gameNow) - session.startTime)
            : (session.fps > 0 ? static_cast<double>(encode.frames) / session.fps : 0.0);

        state.wallSeconds = wall;
        state.contentSeconds = content;
        state.durationSeconds = session.duration;
        state.encodeFps = wall > 0.5 ? static_cast<double>(encode.frames) / wall : 0.0;
        state.frames = static_cast<int32_t>(encode.frames);
        state.width = session.width;
        state.height = session.height;
        state.targetFps = session.fps;
        state.droppedFrames = static_cast<int32_t>(encode.failures);
        state.writeErrors = encode.writeErrors;
        state.convert = record::ActiveConversionMode();
        state.encoder = session.settings.settings.encoder;
        state.pixelFormat = session.settings.settings.pixelFormat;
        state.container = session.settings.settings.container;
        state.hdr = session.settings.settings.hdr;
        state.colorRange = static_cast<int>(session.settings.settings.colorRange);
        state.avOptions = session.settings.settings.avOptions;
        state.bytesWritten = record::BytesWritten();
        state.actualPixelFormat = record::ActivePixelFormatName();
    }

    state.error = runtimeError;
    state.look = lookState;
    return state;
}

void PublishRuntimeState(bool structural = true) {
    {
        std::scoped_lock lock(runtimeStateMutex);
        runtimeState = BuildSessionSnapshotLocked();
    }
    runtimeProgressVersion.fetch_add(1, std::memory_order_release);
    if (structural) {
        runtimeStateVersion.fetch_add(1, std::memory_order_release);
    }
}

// IPC-thread-safe update: refreshes only error/live fields in cached runtimeState without reading
// unlocked game-thread session fields or calling Unity/IL2CPP (GetGameTime).
void PublishRuntimeError(std::string error) {
    {
        std::scoped_lock lock(runtimeStateMutex);
        runtimeError = std::move(error);
        runtimeState.error = runtimeError;
        runtimeState.live = LifecycleState::IsLiveActive();
    }
    runtimeProgressVersion.fetch_add(1, std::memory_order_release);
    runtimeStateVersion.fetch_add(1, std::memory_order_release);
}

void PublishCatalogSnapshot() {
    const std::vector<record::EncoderInfo> encoders = record::ProbedEncoders();
    if (encoders.empty()) return;

    record_ipc::CatalogSpec snapshot;
    snapshot.containers.assign(record::kContainers.begin(), record::kContainers.end());
    snapshot.encoders.reserve(encoders.size());
    for (const auto& encoder : encoders) {
        snapshot.encoders.push_back(record_ipc::FromEngine(encoder));
    }

    std::scoped_lock lock(catalogMutex);
    catalogSnapshot = std::move(snapshot);
}

void RefreshLookState() {
    static int consecutiveMismatch = 0;
    bool retry = false;
    const LookState next = SampleLookState(retry);

    if (LifecycleState::IsLiveActive() && retry && consecutiveMismatch < 10) {
        ++consecutiveMismatch;
        lookStateDirty.store(true, std::memory_order_relaxed);
    } else {
        consecutiveMismatch = 0;
    }
    std::scoped_lock lock(runtimeStateMutex);
    lookState = next;
}

// -------------------- Session Lifecycle & Frame Loop --------------------

void StopRecordingAndRestore(const wchar_t* reason);

bool ValidateRenderTarget() {
    if (!SameRenderTarget(Render::VLSRP::ActiveCameraController(), session.renderTexture)) {
        StopRecordingAndRestore(L"render target replaced");
        return false;
    }
    if (!RenderTargetSizeMatches(session.renderTexture, session.width, session.height)) {
        StopRecordingAndRestore(L"render target resized");
        return false;
    }
    return true;
}

bool CheckTimelineStop(const TimelineInfo& timeline) {
    if (!timeline.director) return false;

    if (timeline.duration > 0.0 && timeline.time >= timeline.duration - kEndMarginSeconds) {
        StopRecordingAndRestore(L"end of timeline");
        return true;
    }

    if (session.lastTimeline >= 0.0) {
        const double delta = timeline.time - session.lastTimeline;
        if (delta < -kRewindThresholdSeconds || delta > kJumpThresholdSeconds) {
            StopRecordingAndRestore(L"timeline discontinuity");
            return true;
        }
    }
    session.lastTimeline = timeline.time;
    return false;
}

void AbortStart(const wchar_t* reason) {
    HdrTarget::SetRequested(false);
    TransitionTo(SessionState::Idle, reason);
    session.look.Restore();
    ReleaseTimeLock(reason);
}

bool FailStart(const wchar_t* reason, const std::string& runtimeMsg, bool abortSession = true) {
    log_write<kLog>(L"[record] recording ignored: {}\n", reason);
    SetRuntimeError(runtimeMsg);
    if (abortSession) AbortStart(reason);
    PublishRuntimeState();
    return false;
}

FrameOutcome AppendOneFrame() {
    void* nativeTexture = ResolveSubmissionNativeTexture(
        session.renderTexture, session.width, session.height, session.settings.settings.hdr
    );
    if (!nativeTexture) {
        StopRecordingAndRestore(L"render target lost");
        return FrameOutcome::Stopped;
    }

    const int64_t pts = PtsForStep(session.contentStep);
    const bool appended = recordSession.submit(nativeTexture, pts);

    ++session.contentStep;
    if (appended) {
        session.consecutiveFailures = 0;
        return FrameOutcome::Appended;
    }

    const record::SessionStats stats = recordSession.stats();
    if (stats.failures <= 3) {
        log_write<kLog>(L"[record] frame submission failed (step {})\n", session.contentStep - 1);
    }
    if (++session.consecutiveFailures >= kMaxConsecutiveFailures) {
        log_write<kLog>(L"[record] {} consecutive frame failures, stopping\n", session.consecutiveFailures);
        StopRecordingAndRestore(L"too many frame failures");
        return FrameOutcome::Stopped;
    }
    return FrameOutcome::Rejected;
}

void ResetRecordingState(const LiveTarget& target) {
    session.fps = std::clamp(session.live.fps, kMinRecordFps, kMaxRecordFps);
    session.settings.context.sourceTexture = target.nativeTexture;
    session.settings.context.width = target.width;
    session.settings.context.height = target.height;
    session.settings.context.fps = session.fps;

    session.renderTexture = target.renderTexture;
    session.sourceTexture = target.nativeTexture;
    session.width = target.width;
    session.height = target.height;
    session.contentStep = 0;
    session.consecutiveFailures = 0;
    session.wallStart = NowSeconds();
    session.lastTimeline = -1.0;
    session.startTime = 0.0;
    session.lastStatsWall = 0.0;
    session.masterDirector = nullptr;
    session.duration = -1.0;
    session.hdrFirstValidFrame = 0;
    SetRecordingFps(session.fps);
}

void StartPendingRecording() {
    void* controller = Render::VLSRP::ActiveCameraController();
    void* nativeTexture = controller
        ? ResolveSubmissionNativeTexture(
              session.renderTexture, session.width, session.height, session.settings.settings.hdr
          )
        : nullptr;
    // HDR capture alternates two targets, so the submission pointer is not stable across frames;
    // its size/format is validated when the target is published instead.
    const bool submissionChanged =
        controller && (!nativeTexture || (!session.settings.settings.hdr && nativeTexture != session.sourceTexture));
    const bool targetChanged = !SameRenderTarget(controller, session.renderTexture) ||
        (controller && !RenderTargetSizeMatches(session.renderTexture, session.width, session.height)) ||
        submissionChanged;
    if (targetChanged) {
        AbortStart(L"render target changed");
        log_write<kLog>(L"[record] recording start cancelled: render target changed\n");
        SetRuntimeError("render target changed");
        PublishRuntimeState();
        return;
    }

    int32_t status = 0;
    if (recordSession.start(session.settings, &status)) {
        TransitionTo(SessionState::Recording, L"encoder started");
        session.path = record::OutputPath();
        session.wallStart = NowSeconds();
        session.startTime = GetGameTime();
        session.duration = QueryTimeline(session.masterDirector, session.duration).duration;
        if (session.live.fullSong) {
            if (RewindAndResumeLive()) {
                log_write<kLog>(L"[record] full-song mode: rewound to 0 and resumed\n");
            } else {
                log_write<kLog>(L"[record] full-song mode: seek unavailable, recording from current time\n");
            }
        }
        if (session.settings.settings.hdr) {
            // Double-buffered HDR capture publishes prevSlot, so the frame rendered after this
            // Update becomes published two renders later (+2).
            HdrTarget::Snapshot snap;
            if (HdrTarget::TryGetTarget(snap)) {
                session.hdrFirstValidFrame = snap.frameCount + 2;
            }
        }
        LifecycleState::RecordingChanged.publish(true);
        session.lastStatsWall = session.wallStart;
        PublishRuntimeState();
        return;
    }

    AbortStart(L"recording start failed");
    const auto err = record::GetLastEncodeError();
    const int32_t finalCode = (err.statusCode != 0) ? err.statusCode : status;
    const wchar_t* const statusName = record::StartStatusToString(finalCode);

    log_write<kLog>(
        L"[record] recording start failed: status={} ({}) details='{}'\n", finalCode, statusName,
        utf8_to_wstr(err.details)
    );

    SetRuntimeError(err.details.empty() ? wstr_to_utf8(statusName) : err.details);
    PublishRuntimeState();
}

bool BeginStartWithTarget() {
    const bool hdr = session.settings.settings.hdr;
    LiveTarget target;
    if (!FindLiveRenderTarget(target, /*logFailure=*/true, /*requireHdrTarget=*/hdr)) {
        return FailStart(L"render target not found", "render target not found");
    }
    if (!record::ValidateSourceTexture(target.nativeTexture, target.width, target.height, hdr)) {
        return FailStart(L"unsupported source target", "unsupported source target");
    }

    if (!IsAspectMatched(target.width, target.height)) {
        const float actualAspect = static_cast<float>(target.width) / static_cast<float>(target.height);
        log_write<kLog>(
            L"[record] render target aspect {:.4f} differs from requested {:.4f}\n", actualAspect,
            Render::GetCurrentLiveTargetAspect()
        );
    }

    ResetRecordingState(target);
    MarkLookStateDirty();
    if (!ApplyTimeLock(ResolveTimelineController())) {
        return FailStart(L"time lock unavailable", "time lock unavailable");
    }

    TransitionTo(SessionState::Pending, L"time lock on");
    SetRuntimeError({});
    PublishRuntimeState();
    log_write<kLog>(L"[record] recording requested: {}x{} {}fps -> engine\n", target.width, target.height, session.fps);
    return true;
}

void PollLookTarget() {
    const double elapsed = NowSeconds() - session.lookWaitStart;
    LiveTarget target;
    bool stable = false;
    if (FindLiveRenderTarget(
            target, /*logFailure=*/false,
            /*requireHdrTarget=*/session.settings.settings.hdr
        )) {
        // HDR capture alternates two targets, so the native pointer cannot be compared across
        // frames; size stability is enough there. The look rebuild path still needs a fixed key.
        const bool same = session.settings.settings.hdr
            ? (session.lookWidth == target.width && session.lookHeight == target.height)
            : (session.lookNativeTexture == target.nativeTexture && session.lookWidth == target.width &&
               session.lookHeight == target.height);
        if (same) {
            ++session.lookStableFrames;
        } else {
            session.lookNativeTexture = target.nativeTexture;
            session.lookWidth = target.width;
            session.lookHeight = target.height;
            session.lookStableFrames = 0;
        }
        // Require the expected aspect so we do not latch onto the pre-switch texture.
        stable = same && session.lookStableFrames >= 1 && IsAspectMatched(target.width, target.height);
    }

    if (stable) {
        BeginStartWithTarget();
        return;
    }
    if (elapsed > kLookRebuildTimeoutSeconds) {
        FailStart(L"render target rebuild timeout", "render target rebuild timeout");
    }
}

void UpdateRecording() {
    if (session.state == SessionState::WaitingForTarget) {
        PollLookTarget();
        return;
    }
    if (session.state == SessionState::Pending) {
        StartPendingRecording();
        return;
    }
    if (session.state != SessionState::Recording) return;

    if (!ValidateRenderTarget()) return;

    if (session.hdrFirstValidFrame != 0) {
        HdrTarget::Snapshot snap;
        if (!HdrTarget::TryGetTarget(snap)) {
            StopRecordingAndRestore(L"render target lost");
            return;
        }
        if (snap.frameCount < session.hdrFirstValidFrame) return;
        session.hdrFirstValidFrame = 0;
        session.startTime = GetGameTime();
    }

    if (AppendOneFrame() == FrameOutcome::Stopped) return;

    if (recordSession.write_errors() > 0) {
        StopRecordingAndRestore(L"muxer write failed");
        return;
    }

    CheckTimelineStop(QueryTimeline(session.masterDirector, session.duration));

    const double now = NowSeconds();
    if (now - session.lastStatsWall >= kStatsIntervalSeconds) {
        session.lastStatsWall = now;
        PublishRuntimeState(/*structural=*/false);
    }
}

bool StartRecordingRequest() {
    record_ipc::StartRequest request;
    if (!TakePendingStartRequest(request)) {
        return FailStart(
            L"no start request from the frontend", "no start request from the frontend",
            /*abortSession=*/false
        );
    }
    if (IsRecordingOrPending()) {
        return FailStart(
            L"a session is already active", "recording already active",
            /*abortSession=*/false
        );
    }
    if (!LifecycleState::IsLiveActive()) {
        return FailStart(L"not in Live", "not in Live", /*abortSession=*/false);
    }
    if (!State::IsD3D11()) {
        return FailStart(L"D3D11 graphics backend required", "D3D11 only", /*abortSession=*/false);
    }

    record_ipc::CatalogSpec catalog;
    if (!GetCatalogSnapshot(catalog)) {
        return FailStart(
            L"encoder catalog not ready", "encoder catalog not ready",
            /*abortSession=*/false
        );
    }
    if (const auto invalid = record_ipc::ValidateStartRequest(request, &catalog);
        invalid != record_ipc::StartRequestError::None) {
        const char* const text = record_ipc::StartRequestErrorText(invalid);
        const std::wstring wtext = utf8_to_wstr(text);
        return FailStart(wtext.c_str(), text, /*abortSession=*/false);
    }

    Live::Playback::PostCommand(Live::Playback::Command::Play);

    session.settings = record::StartParams{};
    session.settings.settings = std::move(request.settings);
    session.live = request.live;
    session.path.clear();
    if (!session.look.Apply(session.live.look)) {
        return FailStart(L"presentation override failed", "presentation override failed");
    }

    const bool needHdrCapture = session.settings.settings.hdr;
    HdrTarget::SetRequested(needHdrCapture);
    if (session.look.NeedsRebuild() || needHdrCapture) {
        TransitionTo(
            SessionState::WaitingForTarget,
            session.look.NeedsRebuild() ? L"look override applied" : L"hdr capture target requested"
        );
        session.lookWaitStart = NowSeconds();
        session.lookStableFrames = 0;
        session.lookNativeTexture = nullptr;
        session.lookWidth = 0;
        session.lookHeight = 0;
        log_write<kLog>(
            L"[record] presentation override applied; waiting for render target "
            L"(timeout {:.2f}s)\n",
            kLookRebuildTimeoutSeconds
        );
        PublishRuntimeState();
        return true;
    }

    return BeginStartWithTarget();
}

void StopRecordingAndRestore(const wchar_t* reason) {
    const bool wasRecording = session.state == SessionState::Recording;

    // Flip to Idle first so hooks and runtime snapshots never see a half-torn-down session.
    HdrTarget::SetRequested(false);
    TransitionTo(SessionState::Idle, reason);
    if (wasRecording) recordSession.stop();

    session.look.Restore();
    ReleaseTimeLock(reason);

    session.masterDirector = nullptr;
    session.duration = -1.0;

    if (wasRecording) LifecycleState::RecordingChanged.publish(false);
    SetRuntimeError({});
    PublishRuntimeState();
}

// -------------------- Timeline Update Hook & Subscriptions --------------------

// Campus.Common.Live.CampusLiveTimelineController.Update
void TimelineController_Update_Hook(void* self, const MethodInfo* method) {
    TimelineController_Update_Orig(self, method);

    if (lookStateDirty.exchange(false, std::memory_order_relaxed)) {
        if (lookStateDefer.exchange(0, std::memory_order_acq_rel) > 0) {
            lookStateDirty.store(true, std::memory_order_relaxed);
        } else {
            RefreshLookState();
            PublishRuntimeState();
        }
    }

    if (!self || !LifecycleState::IsLiveActive()) return;

    if (stopRequested.exchange(0, std::memory_order_acq_rel) != 0) {
        StopRecordingAndRestore(L"live bar");
    }

    if (startRequested.exchange(0, std::memory_order_acq_rel) != 0 && StartRecordingRequest()) {
        ResumeLiveIfPresent();
    }

    UpdateRecording();
}

AutoInit _initLiveRecordInput{[] {
    record::SetLogSink([](std::string_view line) { WriteLogLine(std::string(line)); });
    LifecycleState::SetRecordingSecondsGetter(&GetRecordingSeconds);

    LifecycleState::SceneChanged.subscribe([](bool isLive, bool) {
        if (isLive) {
            MarkLookStateDirty();
            return;
        }
        startRequested.store(0, std::memory_order_release);
        stopRequested.store(0, std::memory_order_release);
        {
            record_ipc::StartRequest dropped;
            TakePendingStartRequest(dropped);
        }
        {
            std::scoped_lock lock(runtimeStateMutex);
            lookState = {};
        }
        if (IsRecordingOrPending()) {
            StopRecordingAndRestore(L"live exited");
        } else {
            HdrTarget::SetRequested(false);
            ReleaseTimeLock(L"live exited");
            PublishRuntimeState();
        }
        Render::VLSRP::ClearTemporaryTargetShortEdge();
    });

    Render::VLSRP::RenderTargetChanged.subscribe([] { MarkLookStateDirty(); });
    Live::Sweat::Changed.subscribe([](Live::Sweat::Mode) { MarkLookStateDirty(); });

    if (const char* const adapterLuid = GetGameAdapterLuid()) {
        record::SetEncoderProbeCallback([] { PublishCatalogSnapshot(); });
        record::RequestEncoderProbe({
            .adapterLuid = adapterLuid,
            .runScoped = [](const std::function<void()>& body) {
                const InternalDeviceCreationScope scope;
                body();
            },
        });
    } else {
        log_write<kLog>(L"[record] encoder probe skipped: no D3D11 game device captured\n");
    }
}};

} // namespace

// ==================== Public API ====================

void RequestStart(record::EncoderSettings settings, record_ipc::LiveOptions live) {
    if (!LifecycleState::IsLiveActive()) {
        log_write<kLog>(L"[record] start request dropped: not in Live\n");
        PublishRuntimeError("not in Live");
        return;
    }
    {
        std::scoped_lock lock(pendingRequestMutex);
        pendingStartRequest.settings = std::move(settings);
        pendingStartRequest.live = live;
        hasPendingStartRequest = true;
    }
    PublishRuntimeError({});
    startRequested.store(1, std::memory_order_release);
}

void RequestStop() {
    if (!LifecycleState::IsLiveActive()) {
        log_write<kLog>(L"[record] stop request dropped: not in Live\n");
        return;
    }
    stopRequested.store(1, std::memory_order_release);
}

bool GetCatalogSnapshot(record_ipc::CatalogSpec& out) {
    std::scoped_lock lock(catalogMutex);
    if (catalogSnapshot.encoders.empty()) return false;
    out = catalogSnapshot;
    return true;
}

RuntimeState GetRuntimeState() {
    std::scoped_lock lock(runtimeStateMutex);
    return runtimeState;
}

uint64_t GetRuntimeStateVersion() {
    return runtimeStateVersion.load(std::memory_order_acquire);
}

uint64_t GetRuntimeProgressVersion() {
    return runtimeProgressVersion.load(std::memory_order_acquire);
}

} // namespace LiveRecord
