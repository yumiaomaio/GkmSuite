/**
 * @file sheet_scale.cpp
 * @brief Sheet scale factor adaptation to prevent oversized canvas elements in landscape.
 *
 * Key Mechanisms:
 * - Expand Baseline & Target Clamping: Computes Unity `CanvasScaler` `Expand` baseline
 *   (`min(w / refW, h / refH)`) so 16:9, 16:10, and 21:9+ ultrawide sheets all clamp to `screenH / refW`,
 *   restoring 1920px logical height without over-shrinking.
 * - Per-Canvas Metadata & Pruning: Tracks `CanvasScaler` resolution/mode per tracked `Canvas` by
 *   Unity InstanceID with weak GC handles, pruning collected or destroyed instances without
 *   dereferencing freed managed memory or colliding on GC address reuse.
 * - Native Landscape Exemption: Excludes `TutorialTips` and `TutorialLandscapeTips`, and gates clamping
 *   on active F12 forced landscape (`Window::IsActive()`) so native unhooked modes (e.g. standalone
 *   windowed Live) stay untouched while F12-active sessions clamp all vertical sheets consistently.
 */

#include "core/hook_registry.hpp"
#include "core/util/log.hpp"
#include "core/util/platform.hpp"
#include "il2cpp/unity/object.hpp"
#include "il2cpp/unity/transform.hpp"
#include "landscape/window/controller.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace {

// ==================== Constants & Types ====================
constexpr bool kLog = true;
constexpr float kScaleTolerance = 0.05f;
constexpr float kDefaultRefWidth = 1920.0f;
constexpr float kDefaultRefHeight = 1080.0f;
constexpr int kScaleModeWithScreenSize = 1;
constexpr int kMatchModeMatchWidthOrHeight = 0;
constexpr int kMatchModeExpand = 1;
constexpr int kMatchModeShrink = 2;

struct SheetCanvasState {
    void* canvasWeakHandle = nullptr;
    void* campusCanvasWeakHandle = nullptr;
    float refWidth = kDefaultRefWidth;
    float refHeight = kDefaultRefHeight;
    int scaleMode = kScaleModeWithScreenSize;
    int matchMode = kMatchModeExpand;
    float matchWidthOrHeight = 0.0f;
};

// ==================== IL2CPP Metadata Reflection ====================
using Canvas_get_scaleFactor_t = float (*)(void* self, const MethodInfo* method);
using Canvas_get_isRootCanvas_t = bool (*)(void* self, const MethodInfo* method);
using ForceUpdateCanvases_t = void (*)(const MethodInfo* method);

il2cpp::AutoClass _clsCanvas{"Canvas", "UnityEngine", "UnityEngine.UIModule"};
il2cpp::AutoClass _clsSheetCommon{"SheetCommonView", "Campus.Common", "Assembly-CSharp"};
il2cpp::AutoClass _clsCampusCanvas{"CampusCanvas", "Campus.Common", "campus-submodule.Runtime"};
il2cpp::AutoClass _clsCanvasScaler{"CanvasScaler", "UnityEngine.UI", "UnityEngine.UI"};

il2cpp::AutoMethod<Canvas_get_scaleFactor_t> _fnGetScaleFactor{&_clsCanvas, "get_scaleFactor"};
il2cpp::AutoMethod<Canvas_get_isRootCanvas_t> _fnIsRootCanvas{&_clsCanvas, "get_isRootCanvas"};
il2cpp::AutoMethod<ForceUpdateCanvases_t> _fnForceUpdateCanvases{&_clsCanvas, "ForceUpdateCanvases"};

il2cpp::AutoField _offSheetRoot{&_clsSheetCommon, "_sheetRoot"};
il2cpp::AutoField _offCanvas{&_clsSheetCommon, "_canvas"};
il2cpp::AutoField _offUnityCanvas{&_clsCampusCanvas, "_canvas"};
il2cpp::AutoField _offScaler{&_clsCampusCanvas, "_canvasScaler"};
il2cpp::AutoField _offUiScaleMode{&_clsCanvasScaler, "m_UiScaleMode"};
il2cpp::AutoField _offRefRes{&_clsCanvasScaler, "m_ReferenceResolution"};
il2cpp::AutoField _offScreenMatchMode{&_clsCanvasScaler, "m_ScreenMatchMode"};
il2cpp::AutoField _offMatchWidthOrHeight{&_clsCanvasScaler, "m_MatchWidthOrHeight"};

// ==================== Internal State ====================
std::unordered_map<int32_t, SheetCanvasState> sheetCanvases;

// ==================== Hook Declarations & Orig ====================
void SheetCommonView_Initialize_Hook(void* self, const MethodInfo* method);
decltype(&SheetCommonView_Initialize_Hook) SheetCommonView_Initialize_Orig = nullptr;

void Canvas_set_scaleFactor_Hook(void* self, float value, const MethodInfo* method);
decltype(&Canvas_set_scaleFactor_Hook) Canvas_set_scaleFactor_Orig = nullptr;

void CampusCanvas_OnEnable_Hook(void* self, const MethodInfo* method);
decltype(&CampusCanvas_OnEnable_Hook) CampusCanvas_OnEnable_Orig = nullptr;

// ==================== Auto Registration ====================
AutoHookMethod _regSheetCommonInitialize{
    &_clsSheetCommon, "Initialize", 0, SheetCommonView_Initialize_Hook, &SheetCommonView_Initialize_Orig
};

AutoHookMethod _regScaleFactor{
    &_clsCanvas, "set_scaleFactor", {"System.Single"}, Canvas_set_scaleFactor_Hook, &Canvas_set_scaleFactor_Orig
};

AutoHookMethod _regCampusCanvasOnEnable{
    &_clsCampusCanvas, "OnEnable", 0, CampusCanvas_OnEnable_Hook, &CampusCanvas_OnEnable_Orig
};

// ==================== Implementation & Slices ====================

// -------------------- Sheet Layout Helpers --------------------

bool ShouldBypassSheetScale(const RectSize& clientSize) {
    return !Window::IsActive() || !clientSize.IsLandscape();
}

void ReadScalerState(void* campusCanvas, SheetCanvasState& state) {
    if (!unity::GetNativePtr(campusCanvas)) return;

    void* scaler = _offScaler.Ref(campusCanvas);
    if (!unity::GetNativePtr(scaler)) return;

    if (const int* mode = _offUiScaleMode.Ptr<int>(scaler)) {
        state.scaleMode = *mode;
    }
    if (const float* referenceResolution = _offRefRes.Ptr<float>(scaler);
        referenceResolution && referenceResolution[0] > 0.0f && referenceResolution[1] > 0.0f) {
        state.refWidth = referenceResolution[0];
        state.refHeight = referenceResolution[1];
    }
    if (const int* matchMode = _offScreenMatchMode.Ptr<int>(scaler)) {
        state.matchMode = *matchMode;
    }
    if (const float* matchWeight = _offMatchWidthOrHeight.Ptr<float>(scaler)) {
        state.matchWidthOrHeight = std::clamp(*matchWeight, 0.0f, 1.0f);
    }
}

float ComputeBaselineScaleFactor(const RectSize& clientSize, const SheetCanvasState& state) {
    const float widthRatio = static_cast<float>(clientSize.width) / state.refWidth;
    const float heightRatio = static_cast<float>(clientSize.height) / state.refHeight;
    switch (state.matchMode) {
    case kMatchModeExpand:
        return std::min(widthRatio, heightRatio);
    case kMatchModeShrink:
        return std::max(widthRatio, heightRatio);
    case kMatchModeMatchWidthOrHeight: {
        const float logWidth = std::log2(widthRatio);
        const float logHeight = std::log2(heightRatio);
        return std::pow(2.0f, logWidth + (logHeight - logWidth) * state.matchWidthOrHeight);
    }
    default:
        return widthRatio;
    }
}

bool TryComputeScaleClamp(
    const RectSize& clientSize, const SheetCanvasState& state, float& outBaseline, float& outTarget
) {
    if (ShouldBypassSheetScale(clientSize)) return false;
    // Only clamp horizontal-reference canvases; portrait references already keep 1920px height.
    if (state.scaleMode != kScaleModeWithScreenSize || state.refWidth <= state.refHeight) return false;

    outBaseline = ComputeBaselineScaleFactor(clientSize, state);
    outTarget = static_cast<float>(clientSize.height) / state.refWidth;
    return outBaseline > 0.0f && outTarget > 0.0f && std::fabs(outTarget - outBaseline) > outBaseline * kScaleTolerance;
}

void ApplySheetTargetScale(void* unityCanvas, const SheetCanvasState& state) {
    const auto clientSize = GetClientSize();
    if (!clientSize) return;

    float baseline = 0.0f;
    float target = 0.0f;
    if (!TryComputeScaleClamp(*clientSize, state, baseline, target)) return;

    const float currentScaleFactor = _fnGetScaleFactor(unityCanvas, nullptr);
    if (std::fabs(currentScaleFactor - target) <= target * kScaleTolerance) return;
    if (std::fabs(currentScaleFactor - baseline) > baseline * kScaleTolerance) return;

    log_write<kLog && kVerboseLog>(L"[sheet] Active remediation: scaleFactor {:.4f} -> {:.4f}\n", currentScaleFactor, target);
    Canvas_set_scaleFactor_Orig(unityCanvas, target, nullptr);
}

// TutorialTips has its own layout (sheet_tips.cpp); TutorialLandscapeTips is natively horizontal.
bool IsExcludedSheet(void* sheetCommon) {
    void* gameObject = unity::GetGameObject(sheetCommon);
    if (!unity::GetNativePtr(gameObject)) return false;

    for (void* transform = unity::GetGameObjectTransform(gameObject); unity::GetNativePtr(transform);
         transform = unity::GetParent(transform)) {
        void* parentGameObject = unity::GetGameObject(transform);
        if (!unity::GetNativePtr(parentGameObject)) continue;

        const std::wstring_view name = unity::GetName(parentGameObject);
        if (name.contains(L"TutorialTips") || name.contains(L"TutorialLandscapeTips")) {
            return true;
        }
    }
    return false;
}

void ReleaseStateHandles(SheetCanvasState& state) {
    il2cpp::FreeGCHandle(std::exchange(state.canvasWeakHandle, nullptr));
    il2cpp::FreeGCHandle(std::exchange(state.campusCanvasWeakHandle, nullptr));
}

void* ResolveAliveUnityObject(void* weakHandle) {
    void* obj = il2cpp::GetGCHandleTarget(weakHandle);
    return unity::GetNativePtr(obj) ? obj : nullptr;
}

void PruneDeadCanvases() {
    for (auto it = sheetCanvases.begin(); it != sheetCanvases.end();) {
        if (!ResolveAliveUnityObject(it->second.canvasWeakHandle)) {
            ReleaseStateHandles(it->second);
            it = sheetCanvases.erase(it);
        } else {
            ++it;
        }
    }
}

void TrackSheetCanvas(int32_t canvasId, void* unityCanvas, void* campusCanvas, SheetCanvasState& state) {
    if (canvasId == 0) return;

    void* canvasHandle = il2cpp::NewWeakRef(unityCanvas);
    void* campusHandle = il2cpp::NewWeakRef(campusCanvas);
    if (!canvasHandle || !campusHandle) {
        il2cpp::FreeGCHandle(canvasHandle);
        il2cpp::FreeGCHandle(campusHandle);
        return;
    }

    if (auto it = sheetCanvases.find(canvasId); it != sheetCanvases.end()) {
        ReleaseStateHandles(it->second);
        state.canvasWeakHandle = canvasHandle;
        state.campusCanvasWeakHandle = campusHandle;
        it->second = state;
        return;
    }

    state.canvasWeakHandle = canvasHandle;
    state.campusCanvasWeakHandle = campusHandle;
    sheetCanvases.emplace(canvasId, state);
}

void ApplySheetScale(void* sheetCommon) {
    PruneDeadCanvases();

    if (!unity::GetNativePtr(sheetCommon) || IsExcludedSheet(sheetCommon)) return;

    void* campusCanvas = _offCanvas.Ref(sheetCommon);
    if (!unity::GetNativePtr(campusCanvas)) return;

    SheetCanvasState state{};
    ReadScalerState(campusCanvas, state);

    _fnForceUpdateCanvases(nullptr);

    void* nativeSheetRoot = unity::GetNativePtr(_offSheetRoot.Ref(sheetCommon));
    if (!nativeSheetRoot) return;

    if (void* unityCanvas = _offUnityCanvas.Ref(campusCanvas); unity::GetNativePtr(unityCanvas)) {
        TrackSheetCanvas(unity::GetInstanceId(unityCanvas), unityCanvas, campusCanvas, state);
        ApplySheetTargetScale(unityCanvas, state);
    }

    unity::Vector3 scale{1.0f, 1.0f, 1.0f};
    unity::SetLocalScale(nativeSheetRoot, &scale);
}

// -------------------- Sheet Hooks --------------------

// Campus.Common.SheetCommonView.Initialize
void SheetCommonView_Initialize_Hook(void* self, const MethodInfo* method) {
    SheetCommonView_Initialize_Orig(self, method);
    ApplySheetScale(self);
}

// UnityEngine.Canvas.set_scaleFactor
void Canvas_set_scaleFactor_Hook(void* self, float value, const MethodInfo* method) {
    if (!sheetCanvases.empty() && unity::GetNativePtr(self)) {
        if (auto it = sheetCanvases.find(unity::GetInstanceId(self)); it != sheetCanvases.end()) {
            void* campusCanvas = ResolveAliveUnityObject(it->second.campusCanvasWeakHandle);
            if (!campusCanvas) {
                ReleaseStateHandles(it->second);
                sheetCanvases.erase(it);
            } else {
                ReadScalerState(campusCanvas, it->second);
                const auto clientSize = GetClientSize();
                float baseline = 0.0f;
                float target = 0.0f;
                if (clientSize && _fnIsRootCanvas(self, nullptr) &&
                    TryComputeScaleClamp(*clientSize, it->second, baseline, target) &&
                    std::fabs(value - baseline) <= baseline * kScaleTolerance) {
                    log_write<kLog && kVerboseLog>(L"[sheet] Intercepted scale-up: scaleFactor {:.4f} -> {:.4f}\n", value, target);
                    value = target;
                }
            }
        }
    }
    Canvas_set_scaleFactor_Orig(self, value, method);
}

// Campus.Common.CampusCanvas.OnEnable
void CampusCanvas_OnEnable_Hook(void* self, const MethodInfo* method) {
    CampusCanvas_OnEnable_Orig(self, method);

    if (sheetCanvases.empty() || !unity::GetNativePtr(self)) return;

    void* unityCanvas = _offUnityCanvas.Ref(self);
    if (!unity::GetNativePtr(unityCanvas)) return;

    if (auto it = sheetCanvases.find(unity::GetInstanceId(unityCanvas)); it != sheetCanvases.end()) {
        ReadScalerState(self, it->second);
        ApplySheetTargetScale(unityCanvas, it->second);
    }
}

} // namespace
