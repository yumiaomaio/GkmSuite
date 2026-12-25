/**
 * @file quality_tuner.cpp
 * @brief PC graphics, VRAM budget, frame-rate/VSync, SSR/Crowd, LOD, and Shadow overrides.
 *
 * Key Mechanisms:
 * - Recording-Safe Frame-Rate/VSync Unlock: Unlocks targetFrameRate & vSyncCount while
 *   automatically yielding when Live Recording (or pending recording) is active so TimeLock stays exact.
 * - Volume Component & URP Asset Enforcement: Patches `VLScreenSpaceReflection`, `Crowd`, and
 *   `UniversalRenderPipelineAsset` shadow resolutions across preset switches and caches stock values so
 *   hot-reverting back to GameDefault restores cleanly without restart.
 * - SSR 256-Step CB Patch: Keeps `VLScreenSpaceReflection.quality` at legal `High (3)` so
 *   `DownscalePass.SetupTraceSSR` passes enum validation, then rewrites `_Params.y` in place before GPU upload.
 */

#include "core/config/enums.hpp"
#include "core/config/main.hpp"
#include "core/hook_engine.hpp"
#include "core/hook_registry.hpp"
#include "core/util/log.hpp"
#include "il2cpp/api.hpp"
#include "il2cpp/registry.hpp"
#include "il2cpp/types.hpp"
#include "il2cpp/unity/object.hpp"
#include "state/lifecycle_state.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <unordered_map>
#include <unordered_set>

namespace Render::Quality {
namespace {

// ==================== Constants & Types ====================
constexpr bool kLog = true;

// UnityEngine.ThreadPriority.Highest
constexpr int32_t kThreadPriorityHighest = 4;

struct CrowdPreset {
    int32_t drawDetailCount = 0;
    int32_t billboardQuality = 0; // Campus.Crowd.BillboardQuality: 0=None, 2=RES_32, 3=RES_64
};

struct ShadowPreset {
    int32_t mainLightResolution = 2048;
    int32_t additionalLightsResolution = 512;
    int32_t tierLow = 128;
    int32_t tierMedium = 256;
    int32_t tierHigh = 512;
};

struct ParamValueFields {
    il2cpp::DynamicField overrideState{"m_OverrideState"};
    il2cpp::DynamicField value{"m_Value"};
};

struct CachedParamState {
    bool overrideState = false;
    int32_t value = 0;
};

struct ScopedFlag {
    bool& target;
    bool prev;
    explicit ScopedFlag(bool& flag) : target(flag), prev(flag) { target = true; }
    ~ScopedFlag() { target = prev; }
    ScopedFlag(const ScopedFlag&) = delete;
    ScopedFlag& operator=(const ScopedFlag&) = delete;
};

// ==================== IL2CPP Metadata Reflection ====================
using StaticFloatGetFn_t = float (*)(const MethodInfo* method);
using StaticIntGetFn_t = int32_t (*)(const MethodInfo* method);
using StaticObjGetFn_t = void* (*)(const MethodInfo* method);
using FindObjectsAllFn_t = void* (*)(void* typeObj, const MethodInfo* method);

il2cpp::AutoClass _clsQualitySettings{"QualitySettings", "UnityEngine", "UnityEngine.CoreModule"};
il2cpp::AutoClass _clsApplication{"Application", "UnityEngine", "UnityEngine.CoreModule"};
il2cpp::AutoClass _clsResources{"Resources", "UnityEngine", "UnityEngine.CoreModule"};
il2cpp::AutoClass _clsGraphicsSettings{"GraphicsSettings", "UnityEngine.Rendering", "UnityEngine.CoreModule"};
il2cpp::AutoClass _clsCommandBuffer{"CommandBuffer", "UnityEngine.Rendering", "UnityEngine.CoreModule"};
il2cpp::AutoClass _clsQualityManager{"CampusQualityManager", "Campus.Common", "campus-submodule.Runtime"};
il2cpp::AutoClass _clsGameSetting{"GameSetting", "Campus.Common", "Assembly-CSharp"};
il2cpp::AutoClass _clsThreadPriorityMgr{"ThreadPriorityManager", "Campus.Common", "campus-submodule.Runtime"};
il2cpp::AutoClass _clsCampusInitializer{"CampusInitializer", "Campus.Common", "Assembly-CSharp"};

il2cpp::AutoClass _clsVolume{"Volume", "UnityEngine.Rendering", "Unity.RenderPipelines.Core.Runtime"};
il2cpp::AutoClass _clsVolumeProfile{"VolumeProfile", "UnityEngine.Rendering", "Unity.RenderPipelines.Core.Runtime"};
il2cpp::AutoClass _clsCrowd{"Crowd", "Campus.Crowd", "campus-submodule.Runtime"};
il2cpp::AutoClass _clsVLSSR{"VLScreenSpaceReflection", "VL.Rendering", "Unity.RenderPipelines.Universal.Runtime"};
il2cpp::AutoClass _clsDownscalePass{"DownscalePass", "VL.Rendering", "vl-unity.Runtime"};
il2cpp::AutoClass _clsShaderVarSsr{
    "ShaderVariablesScreenSpaceReflection", "VL.Rendering.Shaders", "Unity.RenderPipelines.Universal.Runtime"
};
il2cpp::AutoClass _clsUrpAsset{
    "UniversalRenderPipelineAsset", "UnityEngine.Rendering.Universal", "Unity.RenderPipelines.Universal.Runtime"
};

// CampusQualityManager fields
il2cpp::AutoField _offQMOverrideVolumes{&_clsQualityManager, "_overrideVolumes"};
il2cpp::AutoField _offQMCustomVolume{&_clsQualityManager, "_customVolume"};
il2cpp::AutoField _offQMCustomProfile{&_clsQualityManager, "_customVolumeProfile"};
il2cpp::AutoField _offQMAutoDynRes{&_clsQualityManager, "<IsAutoDynamicResolution>k__BackingField"};
il2cpp::AutoField _offQMTargetFps{&_clsQualityManager, "_targetFrameRate"};

// Volume & VolumeProfile fields
il2cpp::AutoField _offVolumeSharedProfile{&_clsVolume, "sharedProfile"};
il2cpp::AutoField _offVolumeInternalProfile{&_clsVolume, "m_InternalProfile"};
il2cpp::AutoField _offProfileComponents{&_clsVolumeProfile, "components"};

// Crowd, VLScreenSpaceReflection & DownscalePass SSR CB fields
il2cpp::AutoField _offCrowdDetail{&_clsCrowd, "drawDetailCount"};
il2cpp::AutoField _offCrowdBillboard{&_clsCrowd, "billboardQuality"};
il2cpp::AutoField _offVLSSRQuality{&_clsVLSSR, "quality"};
il2cpp::AutoField _offDownscaleSsrCB{&_clsDownscalePass, "shaderVariablesScreenSpaceReflectionCB"};
il2cpp::AutoField _offShaderVarSsrParams{&_clsShaderVarSsr, "_Params"};

// UniversalRenderPipelineAsset shadow resolution fields
il2cpp::AutoField _offUrpMainShadowRes{&_clsUrpAsset, "m_MainLightShadowmapResolution"};
il2cpp::AutoField _offUrpAddShadowRes{&_clsUrpAsset, "m_AdditionalLightsShadowmapResolution"};
il2cpp::AutoField _offUrpTierLow{&_clsUrpAsset, "m_AdditionalLightsShadowResolutionTierLow"};
il2cpp::AutoField _offUrpTierMed{&_clsUrpAsset, "m_AdditionalLightsShadowResolutionTierMedium"};
il2cpp::AutoField _offUrpTierHigh{&_clsUrpAsset, "m_AdditionalLightsShadowResolutionTierHigh"};

// Non-hooked getters
il2cpp::AutoMethod<StaticFloatGetFn_t> _fnGetLodBias{&_clsQualitySettings, "get_lodBias", 0};
il2cpp::AutoMethod<StaticIntGetFn_t> _fnGetTargetFrameRate{&_clsApplication, "get_targetFrameRate", 0};
il2cpp::AutoMethod<StaticIntGetFn_t> _fnGetBgPriority{&_clsApplication, "get_backgroundLoadingPriority", 0};
il2cpp::AutoMethod<FindObjectsAllFn_t> _fnResourcesFindAll{&_clsResources, "FindObjectsOfTypeAll", {"System.Type"}};
il2cpp::AutoMethod<StaticObjGetFn_t> _fnGetCurrentPipeline{&_clsGraphicsSettings, "get_currentRenderPipeline", 0};

// ==================== Internal State ====================
void* activeQualityManager = nullptr;
bool suppressHooks = false;
bool inPresetApply = false;

// Recorded stock values from the game before our overrides, used when hot-reverting back to GameDefault.
float stockMemoryBudget = 1024.0f;
bool hasStockMemoryBudget = false;
float stockLodBias = 0.0f;
bool hasStockLodBias = false;
int32_t stockTargetFps = 60;
bool hasStockTargetFps = false;
bool hasStockVSync = false;
int32_t stockBgPriority = 1; // ThreadPriority.BelowNormal
bool hasStockBgPriority = false;

ParamValueFields crowdDetailFields;
ParamValueFields crowdBillboardFields;
ParamValueFields ssrQualityFields;

std::unordered_map<int32_t, CachedParamState> cachedCrowdDetailStates;
std::unordered_map<int32_t, CachedParamState> cachedCrowdBillboardStates;
std::unordered_map<int32_t, CachedParamState> cachedSsrStates;
std::unordered_map<int32_t, ShadowPreset> cachedShadowStates;
int32_t lastLoggedShadowRes = 0;
int32_t lastLoggedSsrSteps = 0;

thread_local void* activeTraceSsrPass = nullptr;
thread_local void* activeTraceSsrCmd = nullptr;
thread_local int32_t activeTraceSsrSteps = 0;

// ==================== Hook Declarations & Orig ====================
void QualitySettings_SetMemoryBudget_Hook(float value, const MethodInfo* method);
decltype(&QualitySettings_SetMemoryBudget_Hook) QualitySettings_SetMemoryBudget_Orig = nullptr;

void QualitySettings_SetVSyncCount_Hook(int32_t value, const MethodInfo* method);
decltype(&QualitySettings_SetVSyncCount_Hook) QualitySettings_SetVSyncCount_Orig = nullptr;

void QualitySettings_SetLodBias_Hook(float value, const MethodInfo* method);
decltype(&QualitySettings_SetLodBias_Hook) QualitySettings_SetLodBias_Orig = nullptr;

void Application_SetTargetFps_Hook(int32_t value, const MethodInfo* method);
decltype(&Application_SetTargetFps_Hook) Application_SetTargetFps_Orig = nullptr;

void Application_SetBgPriority_Hook(int32_t value, const MethodInfo* method);
decltype(&Application_SetBgPriority_Hook) Application_SetBgPriority_Orig = nullptr;

void QM_OnInitialize_Hook(void* self, const MethodInfo* method);
decltype(&QM_OnInitialize_Hook) QM_OnInitialize_Orig = nullptr;

void QM_SetQuality_Hook(void* self, int32_t level, bool forceApply, const MethodInfo* method);
decltype(&QM_SetQuality_Hook) QM_SetQuality_Orig = nullptr;

void QM_ApplySetting_Hook(
    void* self, int32_t qualitySettingsLevel, int32_t maxBufferPixel, float renderScale, int32_t volumeIndex,
    const MethodInfo* method
);
decltype(&QM_ApplySetting_Hook) QM_ApplySetting_Orig = nullptr;

void QM_SetLODQuality_Hook(void* self, int32_t lod, const MethodInfo* method);
decltype(&QM_SetLODQuality_Hook) QM_SetLODQuality_Orig = nullptr;

void QM_SetReflQuality_Hook(void* self, int32_t reflection, const MethodInfo* method);
decltype(&QM_SetReflQuality_Hook) QM_SetReflQuality_Orig = nullptr;

void QM_SetSystemQuality_Hook(void* self, int32_t systemQuality, const MethodInfo* method);
decltype(&QM_SetSystemQuality_Hook) QM_SetSystemQuality_Orig = nullptr;

void QM_ApplyVsync_Hook(void* self, const MethodInfo* method);
decltype(&QM_ApplyVsync_Hook) QM_ApplyVsync_Orig = nullptr;

void QM_SetTargetFps_Hook(void* self, float value, const MethodInfo* method);
decltype(&QM_SetTargetFps_Hook) QM_SetTargetFps_Orig = nullptr;

void QM_SetAutoDynRes_Hook(void* self, bool value, const MethodInfo* method);
decltype(&QM_SetAutoDynRes_Hook) QM_SetAutoDynRes_Orig = nullptr;

void GameSetting_ApplyFps_Hook(void* self, const MethodInfo* method);
decltype(&GameSetting_ApplyFps_Hook) GameSetting_ApplyFps_Orig = nullptr;

void ThreadPrio_Apply_Hook(void* self, const MethodInfo* method);
decltype(&ThreadPrio_Apply_Hook) ThreadPrio_Apply_Orig = nullptr;

void Downscale_SetupTrace_Hook(void* self, void* cmd, void* cameraData, const MethodInfo* method);
decltype(&Downscale_SetupTrace_Hook) Downscale_SetupTrace_Orig = nullptr;

void CmdBuf_SetBufferData_Hook(void* self, void* buffer, void* data, const MethodInfo* method);
decltype(&CmdBuf_SetBufferData_Hook) CmdBuf_SetBufferData_Orig = nullptr;

void Initializer_AfterLoad_Hook(const MethodInfo* method);
decltype(&Initializer_AfterLoad_Hook) Initializer_AfterLoad_Orig = nullptr;

// ==================== Auto Registration ====================
AutoHookMethod _regSetMemBudget{
    &_clsQualitySettings,
    "set_streamingMipmapsMemoryBudget",
    {"System.Single"},
    QualitySettings_SetMemoryBudget_Hook,
    &QualitySettings_SetMemoryBudget_Orig
};
AutoHookMethod _regSetVSync{
    &_clsQualitySettings,
    "set_vSyncCount",
    {"System.Int32"},
    QualitySettings_SetVSyncCount_Hook,
    &QualitySettings_SetVSyncCount_Orig
};
AutoHookMethod _regSetLodBias{
    &_clsQualitySettings,
    "set_lodBias",
    {"System.Single"},
    QualitySettings_SetLodBias_Hook,
    &QualitySettings_SetLodBias_Orig
};
AutoHookMethod _regAppSetFps{
    &_clsApplication,
    "set_targetFrameRate",
    {"System.Int32"},
    Application_SetTargetFps_Hook,
    &Application_SetTargetFps_Orig
};
AutoHookMethod _regAppSetBgPrio{
    &_clsApplication, "set_backgroundLoadingPriority", 1, Application_SetBgPriority_Hook,
    &Application_SetBgPriority_Orig
};

AutoHookMethod _regQMInit{&_clsQualityManager, "OnInitialize", 0, QM_OnInitialize_Hook, &QM_OnInitialize_Orig};
AutoHookMethod _regQMSetQuality{&_clsQualityManager, "SetQuality", 2, QM_SetQuality_Hook, &QM_SetQuality_Orig};
AutoHookMethod _regQMApplySetting{&_clsQualityManager, "ApplySetting", 4, QM_ApplySetting_Hook, &QM_ApplySetting_Orig};
AutoHookMethod _regQMSetLOD{&_clsQualityManager, "SetLODQuality", 1, QM_SetLODQuality_Hook, &QM_SetLODQuality_Orig};
AutoHookMethod _regQMSetRefl{
    &_clsQualityManager, "SetReflectionQuality", 1, QM_SetReflQuality_Hook, &QM_SetReflQuality_Orig
};
AutoHookMethod _regQMSetSystem{
    &_clsQualityManager, "SetSystemQuality", 1, QM_SetSystemQuality_Hook, &QM_SetSystemQuality_Orig
};
AutoHookMethod _regQMApplyVsync{&_clsQualityManager, "ApplyVsync", 0, QM_ApplyVsync_Hook, &QM_ApplyVsync_Orig};
AutoHookMethod _regQMSetTargetFps{
    &_clsQualityManager, "set_TargetFrameRate", {"System.Single"}, QM_SetTargetFps_Hook, &QM_SetTargetFps_Orig
};
AutoHookMethod _regQMSetAutoDynRes{
    &_clsQualityManager,
    "set_IsAutoDynamicResolution",
    {"System.Boolean"},
    QM_SetAutoDynRes_Hook,
    &QM_SetAutoDynRes_Orig
};
AutoHookMethod _regGameSettingFps{
    &_clsGameSetting, "ApplyTargetFrameRate", 0, GameSetting_ApplyFps_Hook, &GameSetting_ApplyFps_Orig
};
AutoHookMethod _regThreadPrioApply{
    &_clsThreadPriorityMgr, "ApplyPriority", 0, ThreadPrio_Apply_Hook, &ThreadPrio_Apply_Orig
};
AutoHookMethod _regDownscaleSetupTrace{
    &_clsDownscalePass, "SetupTraceSSR", 2, Downscale_SetupTrace_Hook, &Downscale_SetupTrace_Orig
};
AutoHookMethod _regCmdBufSetBufferData{
    &_clsCommandBuffer,
    "SetBufferData",
    {"UnityEngine.ComputeBuffer", "System.Array"},
    CmdBuf_SetBufferData_Hook,
    &CmdBuf_SetBufferData_Orig
};
AutoHookMethod _regAfterSceneLoad{
    &_clsCampusInitializer, "AfterSceneLoad", 0, Initializer_AfterLoad_Hook, &Initializer_AfterLoad_Orig
};

// ==================== Implementation & Slices ====================

// -------------------- Memory, LOD & Loading Priority --------------------

void ApplyMemoryBudget() {
    if (!QualitySettings_SetMemoryBudget_Orig) return;
    const int mb = Config::textureMemoryBudgetMb;
    if (mb > 0) {
        ScopedFlag guard(suppressHooks);
        QualitySettings_SetMemoryBudget_Orig(static_cast<float>(mb), nullptr);
    } else if (hasStockMemoryBudget) {
        ScopedFlag guard(suppressHooks);
        QualitySettings_SetMemoryBudget_Orig(stockMemoryBudget, nullptr);
    }
}

void ApplyLodBias() {
    if (!QualitySettings_SetLodBias_Orig) return;
    const float bias = Config::lodBiasOverride;
    if (bias >= 0.05f) {
        if (!hasStockLodBias) {
            stockLodBias = _fnGetLodBias(nullptr);
            hasStockLodBias = true;
        }
        ScopedFlag guard(suppressHooks);
        QualitySettings_SetLodBias_Orig(bias, nullptr);
    } else if (hasStockLodBias) {
        ScopedFlag guard(suppressHooks);
        QualitySettings_SetLodBias_Orig(stockLodBias, nullptr);
    }
}

void ApplyLoadingPriority() {
    if (!Application_SetBgPriority_Orig) return;
    if (Config::boostLoadingPriority) {
        if (!hasStockBgPriority) {
            stockBgPriority = _fnGetBgPriority(nullptr);
            hasStockBgPriority = true;
        }
        ScopedFlag guard(suppressHooks);
        Application_SetBgPriority_Orig(kThreadPriorityHighest, nullptr);
    } else if (hasStockBgPriority) {
        ScopedFlag guard(suppressHooks);
        Application_SetBgPriority_Orig(stockBgPriority, nullptr);
    }
}

// UnityEngine.QualitySettings.set_streamingMipmapsMemoryBudget
void QualitySettings_SetMemoryBudget_Hook(float value, const MethodInfo* method) {
    if (!suppressHooks) {
        stockMemoryBudget = value;
        hasStockMemoryBudget = true;
        if (Config::textureMemoryBudgetMb > 0) {
            value = static_cast<float>(Config::textureMemoryBudgetMb);
        }
    }
    QualitySettings_SetMemoryBudget_Orig(value, method);
}

// UnityEngine.QualitySettings.set_lodBias
void QualitySettings_SetLodBias_Hook(float value, const MethodInfo* method) {
    if (!suppressHooks) {
        stockLodBias = value;
        hasStockLodBias = true;
        if (Config::lodBiasOverride >= 0.05f) {
            value = Config::lodBiasOverride;
        }
    }
    QualitySettings_SetLodBias_Orig(value, method);
}

// UnityEngine.Application.set_backgroundLoadingPriority
void Application_SetBgPriority_Hook(int32_t value, const MethodInfo* method) {
    if (!suppressHooks) {
        stockBgPriority = value;
        hasStockBgPriority = true;
        if (Config::boostLoadingPriority) {
            value = kThreadPriorityHighest;
        }
    }
    Application_SetBgPriority_Orig(value, method);
}

// Campus.Common.ThreadPriorityManager.ApplyPriority
void ThreadPrio_Apply_Hook(void* self, const MethodInfo* method) {
    ThreadPrio_Apply_Orig(self, method);
    ApplyLoadingPriority();
}

// -------------------- Frame Rate & VSync --------------------

constexpr std::optional<int32_t> ResolveVSyncCount(Config::Enums::VSyncMode mode) {
    using enum Config::Enums::VSyncMode;
    switch (mode) {
    case GameDefault:
        return std::nullopt;
    case Off:
        return 0;
    case EveryVBlank:
        return 1;
    case HalfVBlank:
        return 2;
    }
    return std::nullopt;
}

constexpr std::optional<int32_t> ResolveTargetFps(int configuredFps) {
    if (configuredFps == 0) return std::nullopt;
    if (configuredFps < 0) return -1; // Unity Application.targetFrameRate = -1 -> unlimited
    return std::clamp(configuredFps, 15, 1000);
}

void* ResolveLiveQualityManager() {
    if (unity::GetNativePtr(activeQualityManager)) {
        return activeQualityManager;
    }
    activeQualityManager = unity::FindFirstObject(&_clsQualityManager);
    return activeQualityManager;
}

void ApplyFrameRateAndVsync() {
    void* qm = ResolveLiveQualityManager();
    if (LifecycleState::IsRecordingOrPending()) {
        // Restore stock VSync during Live recording so TimeLock owns frame pacing.
        if (qm && QM_ApplyVsync_Orig) {
            ScopedFlag guard(suppressHooks);
            QM_ApplyVsync_Orig(qm, nullptr);
        }
        return;
    }

    const auto overriddenFps = ResolveTargetFps(Config::targetFps);
    const int32_t targetFps = overriddenFps.value_or(stockTargetFps);
    // Sync _targetFrameRate before ApplyVsync reads it to choose vSyncCount.
    if (qm && (overriddenFps || hasStockTargetFps)) {
        _offQMTargetFps.Write<float>(qm, static_cast<float>(targetFps));
    }

    if (const auto vsync = ResolveVSyncCount(Config::vsyncMode)) {
        if (QualitySettings_SetVSyncCount_Orig) {
            ScopedFlag guard(suppressHooks);
            QualitySettings_SetVSyncCount_Orig(*vsync, nullptr);
        }
    } else if (qm && QM_ApplyVsync_Orig && hasStockVSync) {
        ScopedFlag guard(suppressHooks);
        QM_ApplyVsync_Orig(qm, nullptr);
    }

    if (Application_SetTargetFps_Orig) {
        ScopedFlag guard(suppressHooks);
        Application_SetTargetFps_Orig(targetFps, nullptr);
    }
}

void ApplyAutoDynamicResolution() {
    if (!Config::disableAutoDynamicRes) return;
    if (void* qm = ResolveLiveQualityManager()) {
        _offQMAutoDynRes.Write<bool>(qm, false);
    }
}

// UnityEngine.QualitySettings.set_vSyncCount
void QualitySettings_SetVSyncCount_Hook(int32_t value, const MethodInfo* method) {
    if (!suppressHooks) {
        hasStockVSync = true;
        if (!LifecycleState::IsRecordingOrPending()) {
            if (const auto vsync = ResolveVSyncCount(Config::vsyncMode)) {
                value = *vsync;
            }
        }
    }
    QualitySettings_SetVSyncCount_Orig(value, method);
}

// UnityEngine.Application.set_targetFrameRate
void Application_SetTargetFps_Hook(int32_t value, const MethodInfo* method) {
    if (!suppressHooks) {
        stockTargetFps = value;
        hasStockTargetFps = true;
        if (!LifecycleState::IsRecordingOrPending()) {
            if (const auto fps = ResolveTargetFps(Config::targetFps)) {
                value = *fps;
            }
        }
    }
    Application_SetTargetFps_Orig(value, method);
}

// Campus.Common.CampusQualityManager.ApplyVsync
void QM_ApplyVsync_Hook(void* self, const MethodInfo* method) {
    activeQualityManager = self;
    QM_ApplyVsync_Orig(self, method);
    if (!suppressHooks && !inPresetApply) {
        ApplyFrameRateAndVsync();
    }
}

// Campus.Common.CampusQualityManager.set_TargetFrameRate
void QM_SetTargetFps_Hook(void* self, float value, const MethodInfo* method) {
    activeQualityManager = self;
    if (!suppressHooks) {
        stockTargetFps = static_cast<int32_t>(std::lround(value));
        hasStockTargetFps = true;
        if (!LifecycleState::IsRecordingOrPending()) {
            if (const auto fps = ResolveTargetFps(Config::targetFps)) {
                value = static_cast<float>(*fps);
            }
        }
    }
    QM_SetTargetFps_Orig(self, value, method);
}

// Campus.Common.CampusQualityManager.set_IsAutoDynamicResolution
void QM_SetAutoDynRes_Hook(void* self, bool value, const MethodInfo* method) {
    activeQualityManager = self;
    if (!suppressHooks && Config::disableAutoDynamicRes) {
        value = false;
    }
    QM_SetAutoDynRes_Orig(self, value, method);
}

// Campus.Common.GameSetting.ApplyTargetFrameRate
void GameSetting_ApplyFps_Hook(void* self, const MethodInfo* method) {
    GameSetting_ApplyFps_Orig(self, method);
    ApplyFrameRateAndVsync();
}

// -------------------- Volume Overrides (Crowd & SSR) --------------------

constexpr std::optional<CrowdPreset> ResolveCrowdPreset(Config::Enums::CrowdQualityOverride tier) {
    using enum Config::Enums::CrowdQualityOverride;
    switch (tier) {
    case GameDefault:
        return std::nullopt;
    case BillboardLow:
        return CrowdPreset{256, 2};
    case BillboardHigh:
        return CrowdPreset{1024, 3};
    case Full3D4096:
        return CrowdPreset{4096, 0};
    case Full3DMax:
        return CrowdPreset{32768, 0};
    }
    return std::nullopt;
}

constexpr std::optional<int32_t> ResolveSsrSetting(Config::Enums::SsrQualityOverride tier) {
    using enum Config::Enums::SsrQualityOverride;
    switch (tier) {
    case GameDefault:
        return std::nullopt;
    case Off:
        return 0; // VLSSRQualitySetting.None
    case Low:
        return 1; // Low (32 steps)
    case Medium:
        return 2; // Middle (48 steps)
    case High:
        return 3; // High (96 steps)
    case Ultra:
        return 3; // Uses High (3) in DownscalePass + patches CB _Params.y to 256 steps
    }
    return std::nullopt;
}

template <typename Fn> void VisitDistinctProfiles(void* qm, Fn&& visitor) {
    std::unordered_set<void*> seen;
    auto tryProfile = [&](void* profile) {
        if (unity::GetNativePtr(profile) && seen.insert(profile).second) {
            visitor(profile);
        }
    };
    auto tryVolume = [&](void* volume) {
        if (!unity::GetNativePtr(volume)) return;
        tryProfile(_offVolumeInternalProfile.Ref<void>(volume));
        tryProfile(_offVolumeSharedProfile.Ref<void>(volume));
    };

    if (unity::GetNativePtr(qm)) {
        tryProfile(_offQMCustomProfile.Ref<void>(qm));
        tryVolume(_offQMCustomVolume.Ref<void>(qm));
        void* volumes = _offQMOverrideVolumes.Ref<void>(qm);
        for (void* vol : il2cpp::GetArraySpan<void*>(volumes)) {
            tryVolume(vol);
        }
    }

    for (void* vol : unity::FindAllObjects(&_clsVolume, true)) {
        tryVolume(vol);
    }
}

void ApplyOrRestoreIntParam(
    ParamValueFields& fields, void* param, int32_t instId, std::unordered_map<int32_t, CachedParamState>& cache,
    std::optional<int32_t> targetValue
) {
    if (!param) return;
    if (targetValue) {
        if (!cache.contains(instId)) {
            cache.emplace(
                instId,
                CachedParamState{
                    .overrideState = fields.overrideState.Read<bool>(param),
                    .value = fields.value.Read<int32_t>(param),
                }
            );
        }
        fields.overrideState.Write<bool>(param, true);
        fields.value.Write<int32_t>(param, *targetValue);
    } else if (auto it = cache.find(instId); it != cache.end()) {
        fields.overrideState.Write<bool>(param, it->second.overrideState);
        fields.value.Write<int32_t>(param, it->second.value);
        cache.erase(it);
    }
}

void ApplyVolumeComponentOverrides(void* qm) {
    const auto crowdPreset = ResolveCrowdPreset(Config::crowdQualityOverride);
    const auto ssrPreset = ResolveSsrSetting(Config::ssrQualityOverride);

    VisitDistinctProfiles(qm, [&](void* profile) {
        void* components = _offProfileComponents.Ref<void>(profile);
        const int count = il2cpp::GetListLength(components);
        for (int i = 0; i < count; ++i) {
            void* comp = il2cpp::GetListAt(components, i);
            if (!unity::GetNativePtr(comp)) continue;
            const int32_t instId = unity::GetInstanceId(comp);

            if (unity::IsInstanceOf(comp, &_clsCrowd)) {
                const auto detailTarget =
                    crowdPreset ? std::optional<int32_t>{crowdPreset->drawDetailCount} : std::nullopt;
                const auto billboardTarget =
                    crowdPreset ? std::optional<int32_t>{crowdPreset->billboardQuality} : std::nullopt;
                ApplyOrRestoreIntParam(
                    crowdDetailFields, _offCrowdDetail.Ref<void>(comp), instId, cachedCrowdDetailStates, detailTarget
                );
                ApplyOrRestoreIntParam(
                    crowdBillboardFields, _offCrowdBillboard.Ref<void>(comp), instId, cachedCrowdBillboardStates,
                    billboardTarget
                );
            } else if (unity::IsInstanceOf(comp, &_clsVLSSR)) {
                ApplyOrRestoreIntParam(
                    ssrQualityFields, _offVLSSRQuality.Ref<void>(comp), instId, cachedSsrStates, ssrPreset
                );
            }
        }
    });
}

// -------------------- SSR Raymarch CB Patch --------------------

constexpr std::optional<int32_t> ResolveSsrRaySteps(Config::Enums::SsrQualityOverride tier) {
    return (tier == Config::Enums::SsrQualityOverride::Ultra) ? std::optional<int32_t>{256} : std::nullopt;
}

struct ScopedTraceSsrState {
    ScopedTraceSsrState(void* pass, void* cmd, int32_t steps) {
        activeTraceSsrPass = pass;
        activeTraceSsrCmd = cmd;
        activeTraceSsrSteps = steps;
    }
    ~ScopedTraceSsrState() {
        activeTraceSsrPass = nullptr;
        activeTraceSsrCmd = nullptr;
        activeTraceSsrSteps = 0;
    }
    ScopedTraceSsrState(const ScopedTraceSsrState&) = delete;
    ScopedTraceSsrState& operator=(const ScopedTraceSsrState&) = delete;
};

// IL2CPP field offsets on C# value types include the boxed Il2CppObject header; subtract it for
// inline struct fields and array elements, then advance one float to reach Vector4._Params.y (stepCount).
int32_t GetSsrParamsInlineOffset() {
    if (!_offShaderVarSsrParams) return -1;
    return _offShaderVarSsrParams.offset - static_cast<int32_t>(sizeof(il2cpp::Object));
}

// VL.Rendering.DownscalePass.SetupTraceSSR
void Downscale_SetupTrace_Hook(void* self, void* cmd, void* cameraData, const MethodInfo* method) {
    const auto steps = ResolveSsrRaySteps(Config::ssrQualityOverride);
    if (!steps) {
        lastLoggedSsrSteps = 0;
        Downscale_SetupTrace_Orig(self, cmd, cameraData, method);
        return;
    }

    ScopedTraceSsrState traceGuard(self, cmd, *steps);
    Downscale_SetupTrace_Orig(self, cmd, cameraData, method);
}

// UnityEngine.Rendering.CommandBuffer.SetBufferData
void CmdBuf_SetBufferData_Hook(void* self, void* buffer, void* data, const MethodInfo* method) {
    if (activeTraceSsrCmd && self == activeTraceSsrCmd && il2cpp::GetArrayLength(data) == 1) {
        if (const int32_t paramsInlineOff = GetSsrParamsInlineOffset(); paramsInlineOff >= 0) {
            auto* stepCount = reinterpret_cast<float*>(
                static_cast<std::byte*>(data) + sizeof(il2cpp::Array) + paramsInlineOff + sizeof(float)
            );
            // SetupTraceSSR writes 32/48/96 immediately before ConstantBuffer.Push; raise _Params.y in place.
            if (*stepCount >= 31.0f && *stepCount <= 97.0f) {
                const float prev = *stepCount;
                *stepCount = static_cast<float>(activeTraceSsrSteps);
                if (activeTraceSsrPass && _offDownscaleSsrCB) {
                    il2cpp::detail::FieldWrite<float>(
                        activeTraceSsrPass,
                        _offDownscaleSsrCB.offset + paramsInlineOff + static_cast<int32_t>(sizeof(float)), *stepCount
                    );
                }
                if (lastLoggedSsrSteps != activeTraceSsrSteps) {
                    lastLoggedSsrSteps = activeTraceSsrSteps;
                    log_write<kLog>(L"[quality] SSR Raymarch Steps: {:.0f} -> {}\n", prev, activeTraceSsrSteps);
                }
            }
        }
    }
    CmdBuf_SetBufferData_Orig(self, buffer, data, method);
}

// -------------------- Shadow Resolution --------------------

constexpr std::optional<ShadowPreset> ResolveShadowPreset(Config::Enums::ShadowResolutionOverride tier) {
    using enum Config::Enums::ShadowResolutionOverride;
    switch (tier) {
    case GameDefault:
        return std::nullopt;
    case Res2048:
        return ShadowPreset{2048, 512, 128, 256, 512};
    case Res4096:
        return ShadowPreset{4096, 1024, 256, 512, 1024};
    case Res8192:
        return ShadowPreset{8192, 2048, 512, 1024, 2048};
    }
    return std::nullopt;
}

template <typename Fn> void VisitDistinctUrpAssets(Fn&& visitor) {
    if (!_clsUrpAsset) return;
    std::unordered_set<void*> seen;
    auto tryAsset = [&](void* asset) {
        if (!unity::GetNativePtr(asset) || !unity::IsInstanceOf(asset, &_clsUrpAsset)) return;
        if (seen.insert(asset).second) {
            visitor(asset);
        }
    };

    tryAsset(_fnGetCurrentPipeline(nullptr));
    if (void* typeObj = il2cpp::GetTypeObject(_clsUrpAsset.klass)) {
        void* arr = _fnResourcesFindAll(typeObj, nullptr);
        for (void* asset : il2cpp::GetArraySpan<void*>(arr)) {
            tryAsset(asset);
        }
    }
}

ShadowPreset ReadUrpShadowState(void* asset) {
    return {
        .mainLightResolution = _offUrpMainShadowRes.Read<int32_t>(asset),
        .additionalLightsResolution = _offUrpAddShadowRes.Read<int32_t>(asset),
        .tierLow = _offUrpTierLow.Read<int32_t>(asset),
        .tierMedium = _offUrpTierMed.Read<int32_t>(asset),
        .tierHigh = _offUrpTierHigh.Read<int32_t>(asset),
    };
}

void WriteUrpShadowState(void* asset, const ShadowPreset& s) {
    _offUrpMainShadowRes.Write<int32_t>(asset, s.mainLightResolution);
    _offUrpAddShadowRes.Write<int32_t>(asset, s.additionalLightsResolution);
    _offUrpTierLow.Write<int32_t>(asset, s.tierLow);
    _offUrpTierMed.Write<int32_t>(asset, s.tierMedium);
    _offUrpTierHigh.Write<int32_t>(asset, s.tierHigh);
}

void ApplyShadowResolutionOverrides() {
    if (!_offUrpMainShadowRes) return;
    const auto preset = ResolveShadowPreset(Config::shadowResolutionOverride);
    int32_t appliedCount = 0;

    VisitDistinctUrpAssets([&](void* asset) {
        const int32_t instId = unity::GetInstanceId(asset);
        if (preset) {
            if (!cachedShadowStates.contains(instId)) {
                cachedShadowStates.emplace(instId, ReadUrpShadowState(asset));
            }
            WriteUrpShadowState(asset, *preset);
            ++appliedCount;
        } else if (auto it = cachedShadowStates.find(instId); it != cachedShadowStates.end()) {
            WriteUrpShadowState(asset, it->second);
            cachedShadowStates.erase(it);
        }
    });

    const int32_t targetRes = preset ? preset->mainLightResolution : 0;
    if (targetRes != lastLoggedShadowRes && (appliedCount > 0 || !preset)) {
        lastLoggedShadowRes = targetRes;
        log_write<kLog>(
            L"[quality] Shadow Resolution: mainLight={}px additional={}px (assets={})\n", targetRes,
            preset ? preset->additionalLightsResolution : 0, appliedCount
        );
    }
}

// -------------------- QualityManager Lifecycle & Subscriptions --------------------

void ApplyPresetOverrides(void* qm) {
    ApplyVolumeComponentOverrides(qm);
    ApplyAutoDynamicResolution();
    ApplyMemoryBudget();
    ApplyLodBias();
    ApplyShadowResolutionOverrides();
    ApplyFrameRateAndVsync();
}

void ApplyAll() {
    ApplyLoadingPriority();
    ApplyPresetOverrides(ResolveLiveQualityManager());
}

// Campus.Common.CampusQualityManager.OnInitialize
void QM_OnInitialize_Hook(void* self, const MethodInfo* method) {
    QM_OnInitialize_Orig(self, method);
    activeQualityManager = self;
    ApplyAll();
}

// Campus.Common.CampusQualityManager.SetQuality
void QM_SetQuality_Hook(void* self, int32_t level, bool forceApply, const MethodInfo* method) {
    activeQualityManager = self;
    {
        ScopedFlag batch(inPresetApply);
        QM_SetQuality_Orig(self, level, forceApply, method);
    }
    if (!inPresetApply) {
        ApplyPresetOverrides(self);
    }
}

// Campus.Common.CampusQualityManager.ApplySetting
void QM_ApplySetting_Hook(
    void* self, int32_t qualitySettingsLevel, int32_t maxBufferPixel, float renderScale, int32_t volumeIndex,
    const MethodInfo* method
) {
    activeQualityManager = self;
    {
        ScopedFlag batch(inPresetApply);
        QM_ApplySetting_Orig(self, qualitySettingsLevel, maxBufferPixel, renderScale, volumeIndex, method);
    }
    if (!inPresetApply) {
        ApplyPresetOverrides(self);
    }
}

// Campus.Common.CampusQualityManager.SetLODQuality
void QM_SetLODQuality_Hook(void* self, int32_t lod, const MethodInfo* method) {
    activeQualityManager = self;
    QM_SetLODQuality_Orig(self, lod, method);
    if (!suppressHooks && !inPresetApply) {
        ApplyVolumeComponentOverrides(self);
        ApplyLodBias();
    }
}

// Campus.Common.CampusQualityManager.SetReflectionQuality
void QM_SetReflQuality_Hook(void* self, int32_t reflection, const MethodInfo* method) {
    activeQualityManager = self;
    QM_SetReflQuality_Orig(self, reflection, method);
    if (!suppressHooks && !inPresetApply) {
        ApplyVolumeComponentOverrides(self);
    }
}

// Campus.Common.CampusQualityManager.SetSystemQuality
void QM_SetSystemQuality_Hook(void* self, int32_t systemQuality, const MethodInfo* method) {
    activeQualityManager = self;
    QM_SetSystemQuality_Orig(self, systemQuality, method);
    if (!suppressHooks && !inPresetApply) {
        ApplyLodBias();
        ApplyShadowResolutionOverrides();
    }
}

// Campus.Common.CampusInitializer.AfterSceneLoad
void Initializer_AfterLoad_Hook(const MethodInfo* method) {
    Initializer_AfterLoad_Orig(method);
    if (!hasStockTargetFps) {
        stockTargetFps = _fnGetTargetFrameRate(nullptr);
        hasStockTargetFps = true;
    }
    ApplyAll();
    log_write<kLog>(L"[quality] Applied PC quality overrides after scene load\n");
}

AutoInit _subQualityLifecycle{[] {
    HookEngine::ConfigChanged.subscribe([] { ApplyAll(); });
    LifecycleState::SceneChanged.subscribe([](bool, bool) { ApplyAll(); }, 20);
    LifecycleState::RecordingChanged.subscribe([](bool) { ApplyFrameRateAndVsync(); }, 20);
}};

} // namespace
} // namespace Render::Quality
