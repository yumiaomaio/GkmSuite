/**
 * @file swing_physics_fix.cpp
 * @brief Fixed-60Hz timebase patch with output interpolation for ActorAnimationSwingJobSkeleton.
 *
 * The game's swing physics solver steps a hardcoded 0.01667f seconds on every rendered frame
 * regardless of real deltaTime. This patch hooks both the IL2CPP fallback and the Burst-compiled
 * SSE2/AVX2 variants inside lib_burst_generated.dll using zero-dependency PE/.pdata structural
 * locating anchored on dynamically resolved IL2CPP struct offsets.
 *
 * Above 60fps, a floor accumulator rate-limits simulation steps to 60Hz (at most 1 step per frame)
 * and blends the last two committed physics samples into AnimationStream (nlerp for Swing/Breast
 * local rotations, lerp for Slide local positions). At or below 60fps, it runs a single native step
 * per frame to avoid multi-step re-entry against a frozen animated pose.
 */

#include "core/config/main.hpp"
#include "core/hook_registry.hpp"
#include "core/util/log.hpp"
#include "il2cpp/api.hpp"
#include "il2cpp/registry.hpp"
#include "il2cpp/types.hpp"
#include "state/lifecycle_state.hpp"
#include "state/state_core.hpp"

#include <windows.h>

#include <minhook.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <set>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

// ==================== Constants & Types ====================

constexpr bool kLog = true;

constexpr float kPhysicsStep = 0.01667f;
constexpr float kSingleStepThreshold = kPhysicsStep - 0.0005f;
constexpr int32_t kObjectHeaderSize = 0x10;
constexpr int32_t kInvalidHandleIndex = -1;
constexpr int kMaxBurstHooks = 4;
constexpr auto kEvictInterval = std::chrono::seconds(30);

using InvokeOriginalFn = void (*)(void* context);
using GetDeltaTimeFn = float (*)(void* stream);
using StreamReadFn = void (*)(void* handle, void* stream, float* out);
using StreamWriteFn = void (*)(void* handle, void* stream, float* value);
using BurstProcessAnimationFn = void (*)(void* skeleton, void* stream);

struct UnsafeListHead {
    uint8_t* ptr;
    int32_t length;
    int32_t capacity;
};

struct StreamHandle {
    uint32_t bindingsVersion;
    int32_t handleIndex;
    int32_t skeletonIndex;
};

struct Layout {
    size_t dynamicBones = 0;
    size_t staticBones = 0;
    size_t chainBones = 0;
    size_t breastBones = 0;
    size_t time = 0;
    size_t dynamicBoneSize = 0;
    size_t chainBoneSize = 0;
    size_t breastBoneSize = 0;

    // Optional output-interpolation handle layout.
    size_t dynActive = 0;
    size_t dynChildIndex = 0;
    size_t dynDynamicType = 0;
    size_t dynDriven = 0;
    size_t breastLeft = 0;
    size_t breastRight = 0;
    size_t settingBreast = 0;
    bool interpReady = false;
};

struct Region {
    UnsafeListHead* list = nullptr;
    size_t elementSize = 0;

    [[nodiscard]] size_t Bytes() const {
        if (!list || !list->ptr || list->length <= 0) return 0;
        return static_cast<size_t>(list->length) * elementSize;
    }
};

struct Regions {
    std::array<Region, 3> items{};

    [[nodiscard]] size_t TotalBytes() const {
        size_t total = 0;
        for (const auto& r : items) total += r.Bytes();
        return total;
    }

    void Save(std::vector<uint8_t>& out) const {
        out.resize(TotalBytes());
        size_t offset = 0;
        for (const auto& r : items) {
            const size_t bytes = r.Bytes();
            if (bytes > 0) std::memcpy(out.data() + offset, r.list->ptr, bytes);
            offset += bytes;
        }
    }

    void Load(const std::vector<uint8_t>& in) const {
        if (in.size() != TotalBytes()) return;
        size_t offset = 0;
        for (const auto& r : items) {
            const size_t bytes = r.Bytes();
            if (bytes > 0) std::memcpy(r.list->ptr, in.data() + offset, bytes);
            offset += bytes;
        }
    }

    [[nodiscard]] bool Equals(const std::vector<uint8_t>& in) const {
        if (in.size() != TotalBytes()) return false;
        size_t offset = 0;
        for (const auto& r : items) {
            const size_t bytes = r.Bytes();
            if (bytes > 0 && std::memcmp(r.list->ptr, in.data() + offset, bytes) != 0) return false;
            offset += bytes;
        }
        return true;
    }

    [[nodiscard]] std::array<uintptr_t, 6> Signature() const {
        std::array<uintptr_t, 6> sig{};
        for (size_t i = 0; i < items.size(); ++i) {
            sig[i * 2] = reinterpret_cast<uintptr_t>(items[i].list ? items[i].list->ptr : nullptr);
            sig[i * 2 + 1] = items[i].list ? static_cast<uintptr_t>(items[i].list->length) : 0;
        }
        return sig;
    }
};

struct OutputEntry {
    void* handle = nullptr;
    uint32_t kind = 0; // 0 = localRotation (quat), 1 = localPosition (vec3)
    float value[4]{};
};

struct OutputSample {
    std::vector<OutputEntry> entries;
    bool valid = false;
};

struct ActorState {
    std::mutex mutex;
    float accumulator = 0.0f;
    std::vector<uint8_t> committed;
    std::vector<uint8_t> previous;
    std::array<uintptr_t, 6> signature{};
    OutputSample samplePrevious;
    OutputSample sampleCurrent;
    bool directOutput = false;
    bool valid = false;
    std::atomic<int64_t> lastUsedMs{0};
};

// ==================== IL2CPP Metadata Reflection ====================

il2cpp::AutoClass _clsSwingSkeleton{"ActorAnimationSwingJobSkeleton", "ActorAnimation", "ActorAnimation.Runtime"};
il2cpp::AutoClass _clsDynamicBone{"ActorSwingJobDynamicBone", "ActorAnimation", "ActorAnimation.Runtime"};
il2cpp::AutoClass _clsChainBone{"ActorSwingJobChainBone", "ActorAnimation", "ActorAnimation.Runtime"};
il2cpp::AutoClass _clsBreastBone{"ActorSwingJobBreastBone", "ActorAnimation", "ActorAnimation.Runtime"};
il2cpp::AutoClass _clsBreastSetting{"ActorSwingJobBreastBoneSetting", "ActorAnimation", "ActorAnimation.Runtime"};
il2cpp::AutoClass _clsRwHandle{"ReadWriteTransformHandle", "UnityEngine.Animations.Rigging", "Unity.Animation.Rigging"};
il2cpp::AutoClass _clsStreamHandle{"TransformStreamHandle", "UnityEngine.Animations", "UnityEngine.AnimationModule"};

il2cpp::AutoField _offDynamicBones{&_clsSwingSkeleton, "dynamicBones"};
il2cpp::AutoField _offStaticBones{&_clsSwingSkeleton, "staticBones"};
il2cpp::AutoField _offChainBones{&_clsSwingSkeleton, "chainBones"};
il2cpp::AutoField _offBreastBones{&_clsSwingSkeleton, "breastBones"};
il2cpp::AutoField _offTime{&_clsSwingSkeleton, "_time"};

il2cpp::AutoField _offDynActive{&_clsDynamicBone, "active"};
il2cpp::AutoField _offDynChildIndex{&_clsDynamicBone, "childIndex"};
il2cpp::AutoField _offDynDynamicType{&_clsDynamicBone, "dynamicType"};
il2cpp::AutoField _offDynDriven{&_clsDynamicBone, "driven"};
il2cpp::AutoField _offBreastLeft{&_clsBreastBone, "leftBreastSetting"};
il2cpp::AutoField _offBreastRight{&_clsBreastBone, "rightBreastSetting"};
il2cpp::AutoField _offSettingBreast{&_clsBreastSetting, "breast"};
il2cpp::AutoField _offRwHandleInner{&_clsRwHandle, "m_Handle"};
il2cpp::AutoField _offHandleVersion{&_clsStreamHandle, "m_AnimatorBindingsVersion"};
il2cpp::AutoField _offHandleIndex{&_clsStreamHandle, "handleIndex"};
il2cpp::AutoField _offHandleSkeletonIndex{&_clsStreamHandle, "skeletonIndex"};

il2cpp::AutoIcall<GetDeltaTimeFn> _icallStreamGetDeltaTime{"UnityEngine.Animations.AnimationStream::GetDeltaTime()"};
il2cpp::AutoIcall<StreamReadFn> _icallGetLocalRot{
    "UnityEngine.Animations.TransformStreamHandle::GetLocalRotationInternal_Injected("
    "UnityEngine.Animations.TransformStreamHandle&,UnityEngine.Animations.AnimationStream&,UnityEngine.Quaternion&)"
};
il2cpp::AutoIcall<StreamWriteFn> _icallSetLocalRot{
    "UnityEngine.Animations.TransformStreamHandle::SetLocalRotationInternal_Injected("
    "UnityEngine.Animations.TransformStreamHandle&,UnityEngine.Animations.AnimationStream&,UnityEngine.Quaternion&)"
};
il2cpp::AutoIcall<StreamReadFn> _icallGetLocalPos{
    "UnityEngine.Animations.TransformStreamHandle::GetLocalPositionInternal_Injected("
    "UnityEngine.Animations.TransformStreamHandle&,UnityEngine.Animations.AnimationStream&,UnityEngine.Vector3&)"
};
il2cpp::AutoIcall<StreamWriteFn> _icallSetLocalPos{
    "UnityEngine.Animations.TransformStreamHandle::SetLocalPositionInternal_Injected("
    "UnityEngine.Animations.TransformStreamHandle&,UnityEngine.Animations.AnimationStream&,UnityEngine.Vector3&)"
};

// ==================== Internal State ====================

Layout layout{};
std::atomic<bool> layoutReady{false};
std::atomic<bool> burstAttempted{false};
std::atomic<bool> burstHooked{false};
std::atomic<int> burstHookCount{0};
std::mutex burstInstallMutex;

std::mutex statesMutex;
std::unordered_map<const void*, std::shared_ptr<ActorState>> actorStates;
int64_t lastCleanupMs = 0;

// ==================== Hook Declarations & Orig ====================

void SwingSkeleton_ProcessAnimation_Hook(void* self, void* stream, const MethodInfo* method);
decltype(&SwingSkeleton_ProcessAnimation_Hook) SwingSkeleton_ProcessAnimation_Orig = nullptr;

AutoHookMethod _regSwingProcessAnimation{
    &_clsSwingSkeleton,
    "ProcessAnimation",
    {"UnityEngine.Animations.AnimationStream"},
    SwingSkeleton_ProcessAnimation_Hook,
    &SwingSkeleton_ProcessAnimation_Orig
};

// ==================== Helpers ====================

int64_t NowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

bool TryStructOffset(const il2cpp::AutoField& field, size_t& out) {
    if (field.offset < kObjectHeaderSize) return false;
    out = static_cast<size_t>(field.offset - kObjectHeaderSize);
    return true;
}

size_t QueryValueSize(const il2cpp::AutoClass& cls) {
    if (!cls.klass || !il2cpp::class_value_size) return 0;
    const int32_t sz = il2cpp::class_value_size(cls.klass, nullptr);
    return sz > 0 ? static_cast<size_t>(sz) : 0;
}

// ==================== Output Sampling & Blending ====================

uint32_t ReadStreamVersion(void* stream) {
    uint32_t version = 0;
    std::memcpy(&version, stream, sizeof(version));
    return version;
}

bool HandleUsable(const void* handle, uint32_t streamVersion) {
    const auto* h = static_cast<const StreamHandle*>(handle);
    return h->bindingsVersion == streamVersion &&
           h->handleIndex != kInvalidHandleIndex &&
           h->skeletonIndex != kInvalidHandleIndex;
}

void AppendOutputEntry(std::vector<OutputEntry>& out, void* handle, uint32_t kind, void* stream, uint32_t version) {
    if (!HandleUsable(handle, version)) return;
    OutputEntry entry{.handle = handle, .kind = kind};
    if (kind == 0) _icallGetLocalRot(handle, stream, entry.value);
    else _icallGetLocalPos(handle, stream, entry.value);
    out.push_back(entry);
}

UnsafeListHead* ReadSkeletonList(void* skeleton, size_t off) {
    return *reinterpret_cast<UnsafeListHead**>(static_cast<uint8_t*>(skeleton) + off);
}

bool CaptureOutput(void* skeleton, void* stream, OutputSample& out) {
    out.entries.clear();
    out.valid = false;
    if (!layout.interpReady || !skeleton || !stream) return false;
    const uint32_t version = ReadStreamVersion(stream);

    if (const UnsafeListHead* dyn = ReadSkeletonList(skeleton, layout.dynamicBones); dyn && dyn->ptr) {
        const int32_t count = dyn->length;
        for (int32_t i = 0; i < count; ++i) {
            uint8_t* const bone = dyn->ptr + static_cast<size_t>(i) * layout.dynamicBoneSize;
            if (!bone[layout.dynActive]) continue;
            int32_t childIndex = -1;
            std::memcpy(&childIndex, bone + layout.dynChildIndex, sizeof(childIndex));
            if (childIndex < 0 || childIndex >= count) continue;
            uint8_t* const child = dyn->ptr + static_cast<size_t>(childIndex) * layout.dynamicBoneSize;
            int32_t childType = 0;
            std::memcpy(&childType, child + layout.dynDynamicType, sizeof(childType));
            if (childType == 0) {
                AppendOutputEntry(out.entries, bone + layout.dynDriven, 0, stream, version);
            } else {
                AppendOutputEntry(out.entries, child + layout.dynDriven, 1, stream, version);
            }
        }
    }

    if (const UnsafeListHead* breast = ReadSkeletonList(skeleton, layout.breastBones); breast && breast->ptr) {
        for (int32_t i = 0; i < breast->length; ++i) {
            uint8_t* const elem = breast->ptr + static_cast<size_t>(i) * layout.breastBoneSize;
            AppendOutputEntry(out.entries, elem + layout.breastLeft + layout.settingBreast, 0, stream, version);
            AppendOutputEntry(out.entries, elem + layout.breastRight + layout.settingBreast, 0, stream, version);
        }
    }

    out.valid = true;
    return true;
}

bool CanWriteSample(const OutputSample& sample, void* stream) {
    if (!layout.interpReady || !sample.valid || !stream) return false;
    const uint32_t version = ReadStreamVersion(stream);
    for (const OutputEntry& entry : sample.entries) {
        if (!HandleUsable(entry.handle, version)) return false;
    }
    return true;
}

void WriteBlendedOutput(const OutputSample& from, const OutputSample& to, float alpha, void* stream) {
    if (!layout.interpReady || !to.valid || !stream) return;
    const bool matched = from.valid && from.entries.size() == to.entries.size();
    const float a = std::clamp(alpha, 0.0f, 1.0f);

    for (size_t i = 0; i < to.entries.size(); ++i) {
        const OutputEntry& t = to.entries[i];
        float v[4]{t.value[0], t.value[1], t.value[2], t.value[3]};
        if (matched && from.entries[i].handle == t.handle && from.entries[i].kind == t.kind && a < 1.0f) {
            const float* f = from.entries[i].value;
            if (t.kind == 0) {
                const float dot = f[0] * t.value[0] + f[1] * t.value[1] + f[2] * t.value[2] + f[3] * t.value[3];
                const float sign = dot < 0.0f ? -1.0f : 1.0f;
                float lenSq = 0.0f;
                for (int k = 0; k < 4; ++k) {
                    v[k] = f[k] * (1.0f - a) + t.value[k] * sign * a;
                    lenSq += v[k] * v[k];
                }
                if (lenSq > 1e-12f) {
                    const float inv = 1.0f / std::sqrt(lenSq);
                    for (float& c : v) c *= inv;
                } else {
                    std::memcpy(v, t.value, sizeof(v));
                }
            } else {
                for (int k = 0; k < 3; ++k) {
                    v[k] = f[k] + (t.value[k] - f[k]) * a;
                }
            }
        }
        if (t.kind == 0) _icallSetLocalRot(t.handle, stream, v);
        else _icallSetLocalPos(t.handle, stream, v);
    }
}

// ==================== Runtime Timebase Stepper ====================

Regions CollectRegions(void* skeleton) {
    Regions r{};
    r.items[0] = {ReadSkeletonList(skeleton, layout.dynamicBones), layout.dynamicBoneSize};
    r.items[1] = {ReadSkeletonList(skeleton, layout.chainBones), layout.chainBoneSize};
    r.items[2] = {ReadSkeletonList(skeleton, layout.breastBones), layout.breastBoneSize};
    return r;
}

float& TimeField(void* skeleton) {
    return *reinterpret_cast<float*>(static_cast<uint8_t*>(skeleton) + layout.time);
}

std::shared_ptr<ActorState> AcquireActorState(const void* key) {
    const int64_t now = NowMs();
    std::scoped_lock lock(statesMutex);

    if (now - lastCleanupMs > kEvictInterval.count() * 1000) {
        lastCleanupMs = now;
        const int64_t cutoff = now - kEvictInterval.count() * 1000;
        for (auto it = actorStates.begin(); it != actorStates.end();) {
            if (it->second->lastUsedMs.load(std::memory_order_relaxed) < cutoff) {
                it = actorStates.erase(it);
            } else {
                ++it;
            }
        }
    }

    auto& slot = actorStates[key];
    if (!slot) slot = std::make_shared<ActorState>();
    slot->lastUsedMs.store(now, std::memory_order_relaxed);
    return slot;
}

void RunFixedStep(void* skeleton, void* stream, InvokeOriginalFn invoke, void* context) {
    if (!layoutReady.load(std::memory_order_acquire) || !skeleton || !stream) {
        invoke(context);
        return;
    }

    const Regions regions = CollectRegions(skeleton);
    if (regions.TotalBytes() == 0) {
        invoke(context);
        return;
    }

    const void* key = regions.items[0].list
        ? static_cast<const void*>(regions.items[0].list)
        : static_cast<const void*>(regions.items[2].list);
    if (!key) {
        invoke(context);
        return;
    }

    const std::shared_ptr<ActorState> state = AcquireActorState(key);
    std::scoped_lock stateLock(state->mutex);

    const float dt = _icallStreamGetDeltaTime(stream);
    // Treat dt == 0 (paused / frozen timeline) as pass-through so paused Live seeks
    // update hair/skirt/breast immediately instead of replaying a stale cached pose.
    const bool dtUsable = std::isfinite(dt) && dt > 0.0f && dt < 1.0f;
    const auto signature = regions.Signature();
    const bool sigMatch = state->valid && state->signature == signature;
    const bool eqMatch = sigMatch && regions.Equals(state->committed);

    if (!state->valid || !dtUsable || !sigMatch || !eqMatch) {
        invoke(context);
        regions.Save(state->committed);
        state->previous = state->committed;
        state->signature = regions.Signature();
        state->accumulator = 0.0f;
        state->directOutput = true;
        state->valid = true;
        if (layout.interpReady) {
            CaptureOutput(skeleton, stream, state->sampleCurrent);
            state->samplePrevious = state->sampleCurrent;
        } else {
            state->sampleCurrent.valid = false;
        }
        return;
    }

    state->accumulator += dt;
    // Cap at 1 step/frame: running multiple substeps against a single frozen AnimationStream
    // pose snaps short chains back toward equilibrium whenever the animated root/parent moves.
    int steps = 0;
    float alpha = 1.0f;
    if (dt >= kSingleStepThreshold) {
        steps = 1;
        state->accumulator = 0.0f;
    } else {
        steps = static_cast<int>(std::floor(state->accumulator / kPhysicsStep));
        if (steps > 1) {
            steps = 1;
            state->accumulator = 0.0f;
        } else {
            state->accumulator -= static_cast<float>(steps) * kPhysicsStep;
            alpha = std::clamp(state->accumulator / kPhysicsStep, 0.0f, 1.0f);
        }
    }

    if (steps == 0) {
        if (layout.interpReady && state->sampleCurrent.valid && CanWriteSample(state->sampleCurrent, stream)) {
            TimeField(skeleton) += dt;
            // Avoid snapping backward to samplePrevious when entering a hold frame right after direct output.
            const float holdAlpha = state->directOutput ? 1.0f : alpha;
            WriteBlendedOutput(state->samplePrevious, state->sampleCurrent, holdAlpha, stream);
            return;
        }
        // Fallback when stream bindingsVersion changed since the last captured sample.
        regions.Load(state->previous);
        invoke(context);
        regions.Load(state->committed);
        return;
    }

    state->previous.swap(state->committed);
    invoke(context);
    regions.Save(state->committed);

    if (layout.interpReady) {
        std::swap(state->samplePrevious, state->sampleCurrent);
        CaptureOutput(skeleton, stream, state->sampleCurrent);
        if (!state->samplePrevious.valid) state->samplePrevious = state->sampleCurrent;
        if (alpha < 1.0f) {
            WriteBlendedOutput(state->samplePrevious, state->sampleCurrent, alpha, stream);
            state->directOutput = false;
        } else {
            state->directOutput = true;
        }
    }
}

void EnterSwingHook(void* skeleton, void* stream, InvokeOriginalFn invoke, void* context) {
    if (!Config::enabled || !Config::SwingPhysicsFix) {
        invoke(context);
        return;
    }
    RunFixedStep(skeleton, stream, invoke, context);
}

// ==================== IL2CPP Hook ====================

void SwingSkeleton_ProcessAnimation_Hook(void* self, void* stream, const MethodInfo* method) {
    struct Args {
        void* self;
        void* stream;
        const MethodInfo* method;
    } args{self, stream, method};

    EnterSwingHook(self, stream, [](void* ctx) {
        auto* const a = static_cast<Args*>(ctx);
        SwingSkeleton_ProcessAnimation_Orig(a->self, a->stream, a->method);
    }, &args);
}

// ==================== Burst Structural Locator (Zero External Deps) ====================

struct ModuleView {
    uint8_t* base = nullptr;
    std::vector<std::pair<uint8_t*, uint8_t*>> textRanges;
    std::vector<std::pair<uint8_t*, uint8_t*>> roRanges;
};

bool OpenBurstModule(ModuleView& view) {
    auto* const base = reinterpret_cast<uint8_t*>(GetModuleHandleW(L"lib_burst_generated.dll"));
    if (!base) return false;

    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0 || dos->e_lfanew > 0x1000) return false;
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) return false;

    view.base = base;
    const auto* sec = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++sec) {
        uint8_t* const begin = base + sec->VirtualAddress;
        uint8_t* const end = begin + sec->Misc.VirtualSize;
        if (sec->Characteristics & IMAGE_SCN_MEM_EXECUTE) {
            view.textRanges.emplace_back(begin, end);
        } else if (!(sec->Characteristics & IMAGE_SCN_MEM_WRITE)) {
            if (std::strncmp(reinterpret_cast<const char*>(sec->Name), ".pdata", 6) != 0 &&
                std::strncmp(reinterpret_cast<const char*>(sec->Name), ".reloc", 6) != 0 &&
                std::strncmp(reinterpret_cast<const char*>(sec->Name), ".rsrc", 5) != 0) {
                view.roRanges.emplace_back(begin, end);
            }
        }
    }
    return !view.textRanges.empty();
}

bool InRanges(const std::vector<std::pair<uint8_t*, uint8_t*>>& ranges, const uint8_t* p, size_t size = 0) {
    for (const auto& [begin, end] : ranges) {
        if (p >= begin && p + size <= end) return true;
    }
    return false;
}

uint8_t* FunctionStart(uint8_t* address) {
    DWORD64 imageBase = 0;
    PRUNTIME_FUNCTION entry = RtlLookupFunctionEntry(reinterpret_cast<DWORD64>(address), &imageBase, nullptr);
    for (int guard = 0; entry && guard < 32; ++guard) {
        const auto* info = reinterpret_cast<const uint8_t*>(imageBase + entry->UnwindData);
        const uint8_t flags = info[0] >> 3;
        if (!(flags & UNW_FLAG_CHAININFO)) break;
        const uint8_t codeCount = info[2];
        const auto* chained =
            reinterpret_cast<const RUNTIME_FUNCTION*>(info + 4 + ((codeCount + 1) & ~1) * 2);
        entry = const_cast<PRUNTIME_FUNCTION>(chained);
    }
    return entry ? reinterpret_cast<uint8_t*>(imageBase + entry->BeginAddress) : nullptr;
}

std::pair<uint8_t*, uint8_t*> FunctionRange(uint8_t* start) {
    DWORD64 imageBase = 0;
    const PRUNTIME_FUNCTION entry = RtlLookupFunctionEntry(reinterpret_cast<DWORD64>(start), &imageBase, nullptr);
    if (!entry || imageBase + entry->BeginAddress != reinterpret_cast<DWORD64>(start)) {
        return {nullptr, nullptr};
    }
    return {start, reinterpret_cast<uint8_t*>(imageBase + entry->EndAddress)};
}

bool AccessesRcxDisp(const uint8_t* func, size_t disp, size_t scanLimit) {
    for (size_t i = 0; i + 8 <= scanLimit; ++i) {
        if (func[i] != 0x48 && func[i] != 0x4C) continue;
        for (size_t op = 1; op <= 2; ++op) {
            if (op == 2 && func[i + 1] != 0x0F) break;
            const uint8_t modrm = func[i + 1 + op];
            if ((modrm & 0xC7) == 0x41 && disp < 0x80 && func[i + 2 + op] == disp) return true;
            if ((modrm & 0xC7) == 0x81) {
                uint32_t d = 0;
                std::memcpy(&d, func + i + 2 + op, sizeof(d));
                if (d == disp) return true;
            }
        }
    }
    return false;
}

bool BodyContainsDisp32(const uint8_t* begin, const uint8_t* end, uint32_t disp) {
    for (const uint8_t* p = begin; p + 4 <= end; ++p) {
        uint32_t v = 0;
        std::memcpy(&v, p, sizeof(v));
        if (v == disp) return true;
    }
    return false;
}

bool ValidateProcessAnimationCandidate(const ModuleView& view, uint8_t* candidate) {
    const auto [begin, end] = FunctionRange(candidate);
    if (!begin || end <= begin) return false;
    if (!BodyContainsDisp32(begin, end, static_cast<uint32_t>(layout.time))) return false;

    std::vector<uint8_t*> directCalls;
    for (const uint8_t* p = begin; p + 5 <= end; ++p) {
        if (*p != 0xE8) continue;
        int32_t rel = 0;
        std::memcpy(&rel, p + 1, sizeof(rel));
        uint8_t* const target = const_cast<uint8_t*>(p + 5 + rel);
        if (!InRanges(view.textRanges, target, 0x408)) continue;
        if (FunctionStart(target) != target) continue;
        if (!std::ranges::contains(directCalls, target)) {
            directCalls.push_back(target);
        }
    }

    int staticMatches = 0;
    int breastMatches = 0;
    int dynamicMatches = 0;
    for (uint8_t* target : directCalls) {
        const bool s = AccessesRcxDisp(target, layout.staticBones, 0x400);
        const bool b = AccessesRcxDisp(target, layout.breastBones, 0x400);
        const bool d = AccessesRcxDisp(target, layout.dynamicBones, 0x400);
        if (s && !b && !d) ++staticMatches;
        else if (b && !s && !d) ++breastMatches;
        else if (d && !s && !b) ++dynamicMatches;
    }
    return staticMatches == 1 && breastMatches == 1 && dynamicMatches == 1;
}

std::vector<uint8_t*> FindBurstProcessAnimationTargets(const ModuleView& view) {
    std::vector<uint8_t*> result;

    uint32_t stepBits = 0;
    std::memcpy(&stepBits, &kPhysicsStep, sizeof(stepBits));
    std::vector<uint8_t*> constants;
    for (const auto& [begin, end] : view.roRanges) {
        for (uint8_t* p = begin; p + 4 <= end; p += 4) {
            uint32_t v = 0;
            std::memcpy(&v, p, sizeof(v));
            if (v == stepBits) constants.push_back(p);
        }
    }

    if (!constants.empty()) {
        std::set<uint8_t*> users;
        for (const auto& [begin, end] : view.textRanges) {
            for (uint8_t* p = begin; p + 4 <= end; ++p) {
                int32_t disp = 0;
                std::memcpy(&disp, p, sizeof(disp));
                for (uint8_t* c : constants) {
                    if (p + 4 + disp == c || p + 5 + disp == c) {
                        if (uint8_t* fn = FunctionStart(p)) users.insert(fn);
                    }
                }
            }
        }

        std::unordered_map<uint8_t*, std::vector<uint8_t*>> callerMap;
        for (const auto& [begin, end] : view.textRanges) {
            for (uint8_t* p = begin; p + 5 <= end; ++p) {
                if (*p != 0xE8) continue;
                int32_t rel = 0;
                std::memcpy(&rel, p + 1, sizeof(rel));
                uint8_t* const target = p + 5 + rel;
                if (!users.contains(target)) continue;
                if (uint8_t* caller = FunctionStart(p); caller && !users.contains(caller)) {
                    auto& list = callerMap[caller];
                    if (!std::ranges::contains(list, target)) list.push_back(target);
                }
            }
        }

        for (const auto& [caller, targets] : callerMap) {
            if (targets.size() >= 2 && ValidateProcessAnimationCandidate(view, caller)) {
                result.push_back(caller);
            }
        }
    }

    if (result.empty()) {
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(view.base);
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(view.base + dos->e_lfanew);
        const auto& excDir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
        if (excDir.VirtualAddress != 0 && excDir.Size >= sizeof(RUNTIME_FUNCTION)) {
            const auto* funcs = reinterpret_cast<const RUNTIME_FUNCTION*>(view.base + excDir.VirtualAddress);
            const size_t count = excDir.Size / sizeof(RUNTIME_FUNCTION);
            std::set<uint8_t*> seen;
            for (size_t i = 0; i < count; ++i) {
                uint8_t* const fn = FunctionStart(view.base + funcs[i].BeginAddress);
                if (!fn || !seen.insert(fn).second) continue;
                if (ValidateProcessAnimationCandidate(view, fn)) {
                    result.push_back(fn);
                }
            }
        }
    }

    std::ranges::sort(result);
    return result;
}

template <int Index>
struct BurstHookSlot {
    static inline BurstProcessAnimationFn original = nullptr;

    static void Detour(void* skeleton, void* stream) {
        struct Args {
            void* skeleton;
            void* stream;
        } args{skeleton, stream};

        EnterSwingHook(skeleton, stream, [](void* ctx) {
            auto* const a = static_cast<Args*>(ctx);
            original(a->skeleton, a->stream);
        }, &args);
    }
};

bool InstallBurstSlot(int index, void* target) {
    switch (index) {
    case 0:
        return MH_CreateHook(target, reinterpret_cast<void*>(&BurstHookSlot<0>::Detour),
                             reinterpret_cast<void**>(&BurstHookSlot<0>::original)) == MH_OK &&
               MH_EnableHook(target) == MH_OK;
    case 1:
        return MH_CreateHook(target, reinterpret_cast<void*>(&BurstHookSlot<1>::Detour),
                             reinterpret_cast<void**>(&BurstHookSlot<1>::original)) == MH_OK &&
               MH_EnableHook(target) == MH_OK;
    case 2:
        return MH_CreateHook(target, reinterpret_cast<void*>(&BurstHookSlot<2>::Detour),
                             reinterpret_cast<void**>(&BurstHookSlot<2>::original)) == MH_OK &&
               MH_EnableHook(target) == MH_OK;
    case 3:
        return MH_CreateHook(target, reinterpret_cast<void*>(&BurstHookSlot<3>::Detour),
                             reinterpret_cast<void**>(&BurstHookSlot<3>::original)) == MH_OK &&
               MH_EnableHook(target) == MH_OK;
    default:
        return false;
    }
}

void TryInstallBurstHooks() {
    if (!layoutReady.load(std::memory_order_acquire) || burstHooked.load(std::memory_order_acquire)) return;

    std::scoped_lock lock(burstInstallMutex);
    if (burstHooked.load(std::memory_order_relaxed)) return;

    ModuleView view;
    if (!OpenBurstModule(view)) {
        if (!burstAttempted.exchange(true, std::memory_order_relaxed)) {
            log_write<kLog>(L"[swing] lib_burst_generated.dll not loaded yet; will retry on scene change\n");
        }
        return;
    }

    burstAttempted.store(true, std::memory_order_relaxed);
    const std::vector<uint8_t*> targets = FindBurstProcessAnimationTargets(view);
    if (targets.empty() || targets.size() > kMaxBurstHooks) {
        log_write<kLog>(
            L"[swing] Burst locator found {} candidate(s) (expected 1..{}), skipping Burst hooks\n",
            static_cast<int>(targets.size()), kMaxBurstHooks
        );
        burstHooked.store(true, std::memory_order_release);
        return;
    }

    int installed = 0;
    for (size_t i = 0; i < targets.size(); ++i) {
        const uintptr_t rva = static_cast<uintptr_t>(targets[i] - view.base);
        if (InstallBurstSlot(static_cast<int>(i), targets[i])) {
            ++installed;
            log_write<kLog>(L"[swing] Hooked Burst ProcessAnimation[{}] @ RVA 0x{:X}\n", i, rva);
        } else {
            log_write<kLog>(L"[swing] Failed to hook Burst ProcessAnimation[{}] @ RVA 0x{:X}\n", i, rva);
        }
    }

    burstHookCount.store(installed, std::memory_order_release);
    burstHooked.store(true, std::memory_order_release);
    log_write<kLog>(L"[swing] Burst hooks installed: {}/{}\n", installed, static_cast<int>(targets.size()));
}

void InitSwingPhysicsFix() {
    bool ok = static_cast<bool>(_icallStreamGetDeltaTime);
    ok &= TryStructOffset(_offDynamicBones, layout.dynamicBones);
    ok &= TryStructOffset(_offStaticBones, layout.staticBones);
    ok &= TryStructOffset(_offChainBones, layout.chainBones);
    ok &= TryStructOffset(_offBreastBones, layout.breastBones);
    ok &= TryStructOffset(_offTime, layout.time);
    layout.dynamicBoneSize = QueryValueSize(_clsDynamicBone);
    layout.chainBoneSize = QueryValueSize(_clsChainBone);
    layout.breastBoneSize = QueryValueSize(_clsBreastBone);
    ok &= layout.dynamicBoneSize && layout.chainBoneSize && layout.breastBoneSize;

    // Validate output interpolation handle layouts independently (gracefully falls back if unavailable).
    bool interpOk = static_cast<bool>(_icallGetLocalRot) && static_cast<bool>(_icallSetLocalRot) &&
                    static_cast<bool>(_icallGetLocalPos) && static_cast<bool>(_icallSetLocalPos);
    interpOk &= TryStructOffset(_offDynActive, layout.dynActive);
    interpOk &= TryStructOffset(_offDynChildIndex, layout.dynChildIndex);
    interpOk &= TryStructOffset(_offDynDynamicType, layout.dynDynamicType);
    interpOk &= TryStructOffset(_offDynDriven, layout.dynDriven);
    interpOk &= TryStructOffset(_offBreastLeft, layout.breastLeft);
    interpOk &= TryStructOffset(_offBreastRight, layout.breastRight);
    interpOk &= TryStructOffset(_offSettingBreast, layout.settingBreast);

    size_t rwInnerOff = 0;
    size_t hVerOff = 0;
    size_t hIdxOff = 0;
    size_t hSkelOff = 0;
    interpOk &= TryStructOffset(_offRwHandleInner, rwInnerOff) && rwInnerOff == 0 &&
                QueryValueSize(_clsRwHandle) == sizeof(StreamHandle);
    interpOk &= TryStructOffset(_offHandleVersion, hVerOff) && hVerOff == 0 &&
                TryStructOffset(_offHandleIndex, hIdxOff) && hIdxOff == 4 &&
                TryStructOffset(_offHandleSkeletonIndex, hSkelOff) && hSkelOff == 8;
    layout.interpReady = interpOk;

    log_write<kLog>(
        L"[swing] layout ok={} interp={} offsets(dyn=0x{:X} sta=0x{:X} chn=0x{:X} brs=0x{:X} time=0x{:X}) "
        L"sizes(dyn={} chn={} brs={}) enabled={}\n",
        ok ? 1 : 0,
        interpOk ? 1 : 0,
        layout.dynamicBones, layout.staticBones, layout.chainBones, layout.breastBones, layout.time,
        layout.dynamicBoneSize, layout.chainBoneSize, layout.breastBoneSize,
        Config::SwingPhysicsFix ? 1 : 0
    );

    if (!ok) {
        log_write<kLog>(L"[swing] Layout incomplete; falling back to native physics\n");
        return;
    }

    layoutReady.store(true, std::memory_order_release);
    TryInstallBurstHooks();

    State::SceneLoaded.subscribe([](std::wstring_view) {
        if (!burstHooked.load(std::memory_order_acquire)) {
            TryInstallBurstHooks();
        }
    });
    LifecycleState::SceneChanged.subscribe([](bool, bool) {
        if (!burstHooked.load(std::memory_order_acquire)) {
            TryInstallBurstHooks();
        }
    });
}

AutoInit _initSwingPhysicsFix{&InitSwingPhysicsFix};

} // namespace
