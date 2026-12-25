/**
 * @file hook_installer.cpp
 * @brief Centralized MinHook installer and duplicate-target tracker for all hook types.
 *
 * Key Mechanisms:
 * - Unified MinHook Backend: Native, icall, method, and manual hooks share one TryQueueHook
 *   pipeline and one installedTargets map so duplicate targets are always caught and reported.
 * - Batch Enablement: Hooks are created and queued per phase, then atomically enabled via a
 *   single MH_ApplyQueued call to minimize thread suspension overhead.
 */

#include "core/hook_registry.hpp"
#include "core/util/log.hpp"

#include <windows.h>

#include <minhook.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <format>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

namespace Hooks {
namespace {

// ==================== Constants & Types ====================

constexpr uintptr_t kMinHookMemoryRange = 0x70000000;
constexpr size_t kMinHookBlockSize = 0x1000;

enum class HookErrorKind {
    Duplicate,
    MinHookFailed,
};

struct HookError {
    HookErrorKind kind;
    MH_STATUS status = MH_OK;
};

struct AllocProbeResult {
    bool ok = false;
    DWORD gle = 0;
};

using InitEntry = std::variant<InitFn, VoidInitFn>;

// ==================== Internal State ====================

std::vector<detail::ResolvedHookSpec>& ResolvedQueue() {
    static std::vector<detail::ResolvedHookSpec> queue;
    return queue;
}

std::vector<detail::NativeHookSpec>& NativeQueue() {
    static std::vector<detail::NativeHookSpec> queue;
    return queue;
}

std::vector<InitEntry>& InitQueue() {
    static std::vector<InitEntry> queue;
    return queue;
}

std::unordered_map<void*, void*> installedTargets;
std::atomic<bool> deferredDone{false};
std::atomic<bool> loggedAllocDiag{false};

// ==================== Implementation & Slices ====================

AllocProbeResult ProbeVirtualAlloc(void* candidate, DWORD protect) {
    if (!candidate) return {};
    SetLastError(0);
    void* const mem = VirtualAlloc(candidate, kMinHookBlockSize, MEM_COMMIT | MEM_RESERVE, protect);
    const DWORD gle = mem ? 0 : GetLastError();
    if (mem) VirtualFree(mem, 0, MEM_RELEASE);
    return {mem != nullptr, gle};
}

void LogAllocFailureDiagnostics(void* target) {
    if (loggedAllocDiag.exchange(true, std::memory_order_acq_rel)) return;

    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    const uintptr_t origin = reinterpret_cast<uintptr_t>(target);
    const uintptr_t sysMin = reinterpret_cast<uintptr_t>(si.lpMinimumApplicationAddress);
    const uintptr_t sysMax = reinterpret_cast<uintptr_t>(si.lpMaximumApplicationAddress);
    const uintptr_t minAddr = (origin > kMinHookMemoryRange) ? std::max(sysMin, origin - kMinHookMemoryRange) : sysMin;
    const uintptr_t maxAddr = (sysMax >= kMinHookMemoryRange && origin <= sysMax - kMinHookMemoryRange)
        ? std::min(sysMax, origin + kMinHookMemoryRange)
        : sysMax;
    const uintptr_t gran = si.dwAllocationGranularity ? si.dwAllocationGranularity : 0x10000;

    MEMORY_BASIC_INFORMATION targetMbi{};
    VirtualQuery(target, &targetMbi, sizeof(targetMbi));

    int freeRegions = 0;
    int reservedRegions = 0;
    int committedRegions = 0;
    size_t maxFreeSize = 0;
    void* firstFreeAligned = nullptr;

    uintptr_t cursor = minAddr;
    while (cursor < maxAddr) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (VirtualQuery(reinterpret_cast<void*>(cursor), &mbi, sizeof(mbi)) == 0 || mbi.RegionSize == 0) break;

        if (mbi.State == MEM_FREE) {
            ++freeRegions;
            maxFreeSize = std::max(maxFreeSize, mbi.RegionSize);
            if (!firstFreeAligned) {
                const uintptr_t regionStart = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
                const uintptr_t regionEnd = regionStart + mbi.RegionSize;
                const uintptr_t aligned = (regionStart + gran - 1) & ~(gran - 1);
                if (aligned + kMinHookBlockSize <= regionEnd) {
                    firstFreeAligned = reinterpret_cast<void*>(aligned);
                }
            }
        } else if (mbi.State == MEM_RESERVE) {
            ++reservedRegions;
        } else if (mbi.State == MEM_COMMIT) {
            ++committedRegions;
        }

        const uintptr_t next = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
        if (next <= cursor) break;
        cursor = next;
    }

    const AllocProbeResult probeRwx = ProbeVirtualAlloc(firstFreeAligned, PAGE_EXECUTE_READWRITE);
    const AllocProbeResult probeRw = ProbeVirtualAlloc(firstFreeAligned, PAGE_READWRITE);
    log_write<true>(
        "[hook] alloc diag: target={:p} allocBase={:p} state=0x{:x} protect=0x{:x} | +-1.75GB: free={} (max=0x{:x} "
        "@ {:p}), reserved={}, committed={} | probeRWX={} (gle={}), probeRW={} (gle={})\n",
        target, targetMbi.AllocationBase, targetMbi.State, targetMbi.Protect, freeRegions, maxFreeSize,
        firstFreeAligned, reservedRegions, committedRegions, probeRwx.ok, probeRwx.gle, probeRw.ok, probeRw.gle
    );
}

MH_STATUS QueueHook(void* target, void* detour, void** originalOut, void** trampolineOut) {
    LPVOID localTrampoline = nullptr;
    LPVOID* slot = originalOut ? originalOut : &localTrampoline;
    const MH_STATUS status = MH_CreateHook(target, detour, slot);
    if (status == MH_OK || status == MH_ERROR_ALREADY_CREATED) {
        if (trampolineOut) *trampolineOut = *slot;
        return MH_QueueEnableHook(target);
    }
    return status;
}

[[nodiscard]] std::expected<void, HookError>
TryQueueHook(void* target, void* detour, void** originalOut, const char* label) {
    if (auto it = installedTargets.find(target); it != installedTargets.end()) {
        log_write<true>(
            "[hook] ERROR: duplicate target {} at {:p} — reusing first trampoline, detour skipped\n", label, target
        );
        if (originalOut) *originalOut = it->second;
        return std::unexpected(HookError{.kind = HookErrorKind::Duplicate});
    }

    SetLastError(0);
    void* trampoline = nullptr;
    const MH_STATUS status = QueueHook(target, detour, originalOut, &trampoline);
    if (status != MH_OK) {
        const DWORD lastError = GetLastError();
        log_write<true>(
            "[hook] InstallHook failed ({}): {} (target={:p}, gle={})\n", label, std::to_underlying(status), target,
            lastError
        );
        if (status == MH_ERROR_MEMORY_ALLOC) {
            LogAllocFailureDiagnostics(target);
        }
        return std::unexpected(
            HookError{
                .kind = HookErrorKind::MinHookFailed,
                .status = status,
            }
        );
    }

    installedTargets.emplace(target, trampoline);
    return {};
}

} // namespace

// ==================== Registration Bridge ====================

namespace detail {

void RegisterResolvedHook(const ResolvedHookSpec& spec) {
    if (deferredDone.load(std::memory_order_acquire)) {
        log_write<true>("[hook] '{}' registered AFTER InstallDeferred — ignored\n", spec.label ? spec.label : "(null)");
        return;
    }
    ResolvedQueue().push_back(spec);
}

void RegisterNativeHook(const NativeHookSpec& spec) {
    NativeQueue().push_back(spec);
}

void RegisterInit(InitFn fn) {
    if (deferredDone.load(std::memory_order_acquire)) {
        log_write<true>("[hook] AutoInit registered AFTER InstallDeferred — ignored\n");
        return;
    }
    InitQueue().emplace_back(fn);
}

void RegisterVoidInit(VoidInitFn fn) {
    if (deferredDone.load(std::memory_order_acquire)) {
        log_write<true>("[hook] AutoInit registered AFTER InstallDeferred — ignored\n");
        return;
    }
    InitQueue().emplace_back(fn);
}

InitResult QueueManualHookRaw(void* target, void* detour, void** originalOut, const char* name) {
    const char* label = name ? name : "(null)";
    if (!target || !detour || !originalOut) {
        return std::unexpected(std::format("Invalid hook arguments for {}", label));
    }

    const auto result = TryQueueHook(target, detour, originalOut, label);
    if (result) return {};

    switch (result.error().kind) {
        using enum HookErrorKind;
    case Duplicate:
        return std::unexpected(std::format("Duplicate hook target for {}", label));
    case MinHookFailed:
        return std::unexpected(
            std::format("InstallHook failed for {} ({})", label, std::to_underlying(result.error().status))
        );
    }
    return {};
}

} // namespace detail

// ==================== Public API ====================

bool Initialize() {
    const MH_STATUS status = MH_Initialize();
    if (status != MH_OK) {
        log_write<true>("[hook] MH_Initialize failed: {}\n", std::to_underlying(status));
        return false;
    }
    return true;
}

int InstallNative(NativeHookPhase phase, const char* onlyName) {
    int failures = 0;
    int queued = 0;

    for (const detail::NativeHookSpec& entry : NativeQueue()) {
        if (entry.phase != phase) continue;
        if (onlyName && (!entry.name || std::string_view(entry.name) != onlyName)) continue;
        const char* label = entry.name ? entry.name : "(null)";
        void* const target = entry.target ? entry.target : (entry.resolve ? entry.resolve() : nullptr);
        if (!target) {
            log_write<true>("[hook] native hook skipped (target unavailable): {}\n", label);
            ++failures;
            continue;
        }
        if (TryQueueHook(target, entry.detour, entry.originalOut, label)) {
            ++queued;
        } else {
            ++failures;
        }
    }

    if (queued > 0) {
        if (const MH_STATUS status = MH_ApplyQueued(); status != MH_OK) {
            log_write<true>("[hook] native MH_ApplyQueued failed: {}\n", std::to_underlying(status));
            failures += queued;
        }
    }
    return failures;
}

int InstallDeferred() {
    int failures = 0;

    // Queue core resolved hooks before InitQueue() so core hooks always claim
    // installedTargets ahead of external plugins bootstrapped in AutoInit.
    int icallCount = 0;
    int methodCount = 0;
    for (const detail::ResolvedHookSpec& entry : ResolvedQueue()) {
        if (entry.isIcall)
            ++icallCount;
        else
            ++methodCount;
    }
    log_write<true>("[hook] Installing {} icall hooks, {} method hooks\n", icallCount, methodCount);

    for (const detail::ResolvedHookSpec& entry : ResolvedQueue()) {
        if (!entry.detour) continue;
        const char* label = entry.label ? entry.label : "(null)";
        void* const target = entry.targetSlot ? *entry.targetSlot : nullptr;
        if (!target) {
            log_write<true>("[hook] {} not resolved, skipping: {}\n", entry.isIcall ? "icall" : "method", label);
            ++failures;
            continue;
        }
        if (const auto res = TryQueueHook(target, entry.detour, entry.originalOut, label);
            !res && res.error().kind == HookErrorKind::MinHookFailed) {
            ++failures;
        }
    }

    for (const InitEntry& entry : InitQueue()) {
        if (const auto* voidFn = std::get_if<VoidInitFn>(&entry)) {
            (*voidFn)();
            continue;
        }
        if (const InitResult r = std::get<InitFn>(entry)(); !r) {
            ++failures;
            log_write<true>("[hook] init failed: {}\n", r.error().empty() ? "(no detail)" : r.error());
        }
    }

    if (const MH_STATUS status = MH_ApplyQueued(); status != MH_OK) {
        log_write<true>("[hook] MH_ApplyQueued failed: {}\n", std::to_underlying(status));
        ++failures;
    }

    deferredDone.store(true, std::memory_order_release);
    return failures;
}

unsigned int PreallocateNear(void* target, unsigned int blockCount) {
    return MH_PreallocateBuffers(target, blockCount);
}

} // namespace Hooks
