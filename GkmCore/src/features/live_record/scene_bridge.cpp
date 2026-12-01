/**
 * @file scene_bridge.cpp
 * @brief Game-side Live render target, timeline, and presentation state bridge.
 *
 * Key Mechanisms:
 * - VLSRP & HDR Target Lookup: Resolves active VLSRP RenderTexture dimensions and optionally
 *   pairs them with LiveRecord::HdrTarget double-buffered ARGBHalf textures.
 * - Timeline Traversal: Navigates LiveScenePresenter -> LivePresenter -> Live3DPresenter ->
 *   VLTimelineController -> PlayableDirector for deterministic stop and full-song rewind.
 * - Look Snapshot Sampling: Captures current expand mode, supersample, sweat level, and RT size.
 */

#include "features/live_record/scene_bridge.hpp"
#include "features/live_record/hdr_target.hpp"

#include "core/config/main.hpp"
#include "core/util/log.hpp"
#include "core/util/platform.hpp"
#include "features/live/sweat.hpp"
#include "il2cpp/registry.hpp"
#include "il2cpp/unity/object.hpp"
#include "render/coordinator.hpp"
#include "render/vlsrp.hpp"
#include "state/lifecycle_state.hpp"
#include "state/state_core.hpp"

#include <cmath>
#include <cstdint>

namespace LiveRecord {
namespace {

// ==================== Constants & Types ====================
constexpr bool kLog = true;

using InstanceIntFn       = int32_t (*)(void* self, const MethodInfo* method);
using InstanceDoubleFn    = double (*)(void* self, const MethodInfo* method);
using InstancePtrFn       = void* (*)(void* self, const MethodInfo* method);
using InstanceVoidFloatFn = void (*)(void* self, float value, const MethodInfo* method);
using InstanceVoidFn      = void (*)(void* self, const MethodInfo* method);
using StaticFloatFn       = float (*)(const MethodInfo* method);

// ==================== IL2CPP Metadata Reflection ====================
il2cpp::AutoClass _clsScenePresenter{"LiveScenePresenter", "Campus.Live", "Assembly-CSharp"};
il2cpp::AutoClass _clsLivePresenter{"LivePresenter", "Campus.Live", "Assembly-CSharp"};
il2cpp::AutoClass _clsLivePlayer{"LivePlayerPresenter", "Campus.Live", "Assembly-CSharp"};
il2cpp::AutoClass _clsLive3D{"Live3DPresenter", "Campus.Live", "Assembly-CSharp"};
il2cpp::AutoClass _clsVLTimeline{"VLTimelineController", "VL.Timeline", "vl-unity.Runtime"};
il2cpp::AutoClass _clsVLSRPCam{"VLSRPCameraController", "VL.Rendering", "vl-unity.Runtime"};
il2cpp::AutoClass _clsDirector{"PlayableDirector", "UnityEngine.Playables", "UnityEngine.DirectorModule"};
il2cpp::AutoClass _clsTexture{"Texture", "UnityEngine", "UnityEngine.CoreModule"};
il2cpp::AutoClass _clsTime{"Time", "UnityEngine", "UnityEngine.CoreModule"};

il2cpp::AutoField _offLive{&_clsScenePresenter, "_live"};
il2cpp::AutoField _offSceneLivePlayer{&_clsScenePresenter, "_livePlayer"};
il2cpp::AutoField _offLivePresenterPlayer{&_clsLivePresenter, "_livePlayer"};
il2cpp::AutoField _off3DLive{&_clsLivePlayer, "_3dLive"};
il2cpp::AutoField _off3DController{&_clsLive3D, "_controller"};
il2cpp::AutoField _offMaster{&_clsVLTimeline, "_master"};
il2cpp::AutoField _offVLSRPTarget{&_clsVLSRPCam, "_targetTexture"};

il2cpp::AutoMethod<InstanceDoubleFn> _fnDirectorTime{&_clsDirector, "get_time", 0};
il2cpp::AutoMethod<InstanceDoubleFn> _fnDirectorDuration{&_clsDirector, "get_duration", 0};
il2cpp::AutoMethod<InstanceVoidFloatFn> _fnLiveSeek{&_clsLivePresenter, "Seek", {"System.Single"}};
il2cpp::AutoMethod<InstanceVoidFn> _fnLiveUnPause{&_clsLivePresenter, "UnPause", 0};
il2cpp::AutoMethod<InstanceIntFn> _fnTexWidth{&_clsTexture, "get_width", 0};
il2cpp::AutoMethod<InstanceIntFn> _fnTexHeight{&_clsTexture, "get_height", 0};
il2cpp::AutoMethod<InstancePtrFn> _fnTexNativePtr{&_clsTexture, "GetNativeTexturePtr", 0};
il2cpp::AutoMethod<StaticFloatFn> _fnTime{&_clsTime, "get_time", 0};

} // namespace

// ==================== Public API ====================

void* ResolveTimelineController() {
    void* scene = LifecycleState::GetLiveScenePresenter();
    if (!scene) return nullptr;

    void* live = _offLive.Ref<void>(scene);
    void* player = live ? _offLivePresenterPlayer.Ref<void>(live)
                        : _offSceneLivePlayer.Ref<void>(scene);
    void* live3D = _off3DLive.Ref<void>(player);
    return _off3DController.Ref<void>(live3D);
}

void* ResolveSubmissionNativeTexture(void* renderTexture, int width, int height, bool hdr) {
    if (hdr) {
        HdrTarget::Snapshot snap;
        if (!HdrTarget::TryGetTarget(snap) || snap.width != width || snap.height != height) {
            return nullptr;
        }
        return snap.nativeTexture;
    }
    return renderTexture ? _fnTexNativePtr(renderTexture, nullptr) : nullptr;
}

bool FindLiveRenderTarget(LiveTarget& target, bool logFailure, bool requireHdrTarget) {
    target = {};
    void* cameraController = Render::VLSRP::ActiveCameraController();
    if (!cameraController) {
        cameraController = unity::FindFirstObject<void>(&_clsVLSRPCam);
    }
    void* renderTexture = _offVLSRPTarget.Ref<void>(cameraController);
    if (!renderTexture) {
        if (logFailure) {
            log_write<kLog>(L"[record] recording ignored: VLSRP target texture not found\n");
        }
        return false;
    }

    const int width = _fnTexWidth(renderTexture, nullptr);
    const int height = _fnTexHeight(renderTexture, nullptr);
    if (width <= 0 || height <= 0) {
        if (logFailure) {
            log_write<kLog>(L"[record] recording ignored: invalid render target {}x{}\n", width, height);
        }
        return false;
    }

    void* nativeTexture = _fnTexNativePtr(renderTexture, nullptr);
    if (requireHdrTarget) {
        HdrTarget::Snapshot snap;
        if (!HdrTarget::TryGetTarget(snap) || snap.width != width || snap.height != height ||
            !snap.nativeTexture) {
            if (logFailure) {
                log_write<kLog>(L"[record] recording ignored: HDR capture target not ready ({}x{})\n",
                                width, height);
            }
            return false;
        }
        nativeTexture = snap.nativeTexture;
    }

    target.renderTexture = renderTexture;
    target.nativeTexture = nativeTexture;
    target.width = width;
    target.height = height;
    return true;
}

bool SameRenderTarget(void* controller, void* texture) {
    if (!controller) return true;
    void* currentTarget = _offVLSRPTarget.Ref<void>(controller);
    return currentTarget && currentTarget == texture;
}

bool RenderTargetSizeMatches(void* texture, int width, int height) {
    return _fnTexWidth(texture, nullptr) == width && _fnTexHeight(texture, nullptr) == height;
}

bool IsAspectMatched(int width, int height) {
    if (width <= 0 || height <= 0) return false;
    const float expectedAspect = Render::GetCurrentLiveTargetAspect();
    if (expectedAspect <= 0.01f) return true;
    const float actualAspect = static_cast<float>(width) / static_cast<float>(height);
    return std::abs(actualAspect - expectedAspect) / expectedAspect <= 0.02f;
}

TimelineInfo QueryTimeline(void*& cachedMasterDirector, double cachedDuration) {
    TimelineInfo info;
    if (!cachedMasterDirector) {
        void* controller = ResolveTimelineController();
        cachedMasterDirector = _offMaster.Ref<void>(controller);
    }
    info.director = cachedMasterDirector;
    if (info.director) {
        info.time = _fnDirectorTime(info.director, nullptr);
        info.duration = cachedDuration > 0.0
                            ? cachedDuration
                            : _fnDirectorDuration(info.director, nullptr);
    }
    return info;
}

float GetGameTime() {
    return _fnTime(nullptr);
}

bool RewindAndResumeLive() {
    void* scene = LifecycleState::GetLiveScenePresenter();
    void* live = _offLive.Ref<void>(scene);
    if (!live) return false;
    _fnLiveSeek(live, 0.0f, nullptr);
    _fnLiveUnPause(live, nullptr);
    return true;
}

void ResumeLiveIfPresent() {
    void* scene = LifecycleState::GetLiveScenePresenter();
    if (void* live = _offLive.Ref<void>(scene)) {
        _fnLiveUnPause(live, nullptr);
    }
}

LookState SampleLookState(bool& needsRetry) {
    needsRetry = false;
    LookState next;
    if (!LifecycleState::IsLiveActive()) return next;

    next.valid = true;
    const Render::LiveExpandMode expandMode = Config::LiveExpandMode;
    next.expandMode = static_cast<int>(expandMode);
    next.supersample = Config::liveSupersampleRatio;
    next.sweatLevel = static_cast<int>(Live::Sweat::GetMode());
    if (const auto clientSize = GetClientSize();
        clientSize && clientSize->width > 0 && clientSize->height > 0) {
        next.fillAspect = static_cast<float>(clientSize->width) /
                          static_cast<float>(clientSize->height);
    } else {
        next.fillAspect = State::GetPhysAspect();
    }

    LiveTarget target;
    if (FindLiveRenderTarget(target, /*logFailure=*/false)) {
        next.sourceWidth = target.width;
        next.sourceHeight = target.height;
        needsRetry = !IsAspectMatched(target.width, target.height);
    } else {
        needsRetry = true;
    }
    return next;
}

} // namespace LiveRecord
