/**
 * @file d3d12_compute_compat.cpp
 * @brief Experimental-only D3D12 ComputeShader variant fallback (Direct3D11 DXBC -> Direct3D12).
 *
 * Experimental Status:
 * - Self-contained experimental patch tied to Unity 6000.0.77f1 UnityPlayer.dll signature and
 *   ComputeShader memory layout; intentionally kept isolated from core hook registration via
 *   AddWindowAttachedSink + direct MinHook calls so engine updates never trigger hook-error popups.
 *
 * Key Mechanisms:
 * - Variant In-Place Promotion: PC builds only serialize Direct3D11 (targetRenderer = 2)
 *   ComputeShaderPlatformVariant entries containing cs_5_0 DXBC bytecode. Under -force-d3d12,
 *   ComputeShader::FindOrCreatePlatformVariant looks up targetRenderer = 18, misses, and appends
 *   an empty 0-kernel variant causing FindKernel() exceptions. Since D3D12 consumes DXBC
 *   natively, this hook promotes a populated D3D11 entry (2 -> 18) before lookup proceeds.
 * - Config Gating & Silent Fail-Safe: Only scans/hooks when Config::enabled and
 *   Config::D3d12ComputeCompat are active; resolution, install, or runtime faults log once and
 *   silently disable the patch for the current process without mutating saved config.
 */

#include "core/config/main.hpp"
#include "core/hook_engine.hpp"
#include "core/util/log.hpp"

#include <minhook.h>
#include <windows.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <utility>

namespace {

// ==================== Constants & Types ====================

constexpr bool kLog = true;

constexpr int32_t kGfxRendererDirect3D11 = 2;
constexpr int32_t kGfxRendererDirect3D12 = 18;

// ComputeShader / ComputeShaderPlatformVariant layout in Unity 6000.0.77f1 (UnityPlayer.dll)
constexpr size_t kComputeVariantsDataOffset = 0x28;
constexpr size_t kComputeVariantsSizeOffset = 0x38;
constexpr size_t kMaxSaneVariants = 64;
constexpr size_t kMaxSaneRendererOffset = 0x10000;
constexpr int kMaxLoggedMappings = 32;

struct alignas(8) PlatformVariant {
    int32_t targetRenderer;
    std::array<uint8_t, 0x14> pad0;
    uint64_t kernelsSize;
    std::array<uint8_t, 0x30> pad1;
};

static_assert(offsetof(PlatformVariant, targetRenderer) == 0x00);
static_assert(offsetof(PlatformVariant, kernelsSize) == 0x18);
static_assert(sizeof(PlatformVariant) == 0x50);

using GetGfxDeviceFn = void* (*)();

enum class PromoteStatus : uint8_t {
    Promoted,
    Skipped,
    Fault,
};

struct PromoteResult {
    PromoteStatus status = PromoteStatus::Skipped;
    uint64_t kernels = 0;
};

// ==================== Internal State ====================

GetGfxDeviceFn getGfxDevice = nullptr;
uint32_t gfxDeviceRendererOffset = 0;
std::atomic<int> mappedCount{0};
std::atomic<bool> installAttempted{false};
std::atomic<bool> compatDisabled{false};

// ==================== Hook Declarations & Orig ====================

void* FindOrCreatePlatformVariant_Hook(void* computeShader);
decltype(&FindOrCreatePlatformVariant_Hook) FindOrCreatePlatformVariant_Orig = nullptr;

// ==================== Implementation & Slices ====================

// -------------------- Variant Promotion & Detour --------------------

void DisableCompatSilently(const wchar_t* reason) {
    if (!compatDisabled.exchange(true, std::memory_order_acq_rel)) {
        log_write<kLog>(L"[d3d12] {} — silently disabling d3d12_compute_compat for this session\n", reason);
    }
}

// Trivial std::optional<T> returns avoid MSVC C2712 unwinding inside __try.
[[nodiscard]] std::optional<int32_t> TryReadCurrentRenderer() {
    if (!getGfxDevice || gfxDeviceRendererOffset == 0) return std::nullopt;
    __try {
        void* const gfx = getGfxDevice();
        if (!gfx) return std::nullopt;
        return *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(gfx) + gfxDeviceRendererOffset);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return std::nullopt;
    }
}

[[nodiscard]] PromoteResult TryPromoteD3D11Variant(void* computeShader) {
    if (!computeShader) return {.status = PromoteStatus::Skipped};

    __try {
        auto* const base = reinterpret_cast<uint8_t*>(computeShader);
        auto* const variantsData = *reinterpret_cast<PlatformVariant* const*>(base + kComputeVariantsDataOffset);
        const uint64_t variantsSize = *reinterpret_cast<const uint64_t*>(base + kComputeVariantsSizeOffset);
        if (variantsSize > kMaxSaneVariants || (variantsSize > 0 && !variantsData)) {
            return {.status = PromoteStatus::Fault};
        }
        if (!variantsData || variantsSize == 0) return {.status = PromoteStatus::Skipped};

        PlatformVariant* d3d11Variant = nullptr;
        for (PlatformVariant& variant : std::span{variantsData, static_cast<size_t>(variantsSize)}) {
            if (variant.targetRenderer == kGfxRendererDirect3D12) return {.status = PromoteStatus::Skipped};
            if (!d3d11Variant && variant.targetRenderer == kGfxRendererDirect3D11 && variant.kernelsSize > 0) {
                d3d11Variant = &variant;
            }
        }
        if (!d3d11Variant) return {.status = PromoteStatus::Skipped};

        const LONG prev = InterlockedCompareExchange(
            reinterpret_cast<volatile LONG*>(&d3d11Variant->targetRenderer), kGfxRendererDirect3D12,
            kGfxRendererDirect3D11
        );
        if (prev != kGfxRendererDirect3D11) return {.status = PromoteStatus::Skipped};
        return {.status = PromoteStatus::Promoted, .kernels = d3d11Variant->kernelsSize};
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return {.status = PromoteStatus::Fault};
    }
}

void MaybePromoteVariant(void* computeShader) {
    const auto renderer = TryReadCurrentRenderer();
    if (!renderer) {
        DisableCompatSilently(L"Failed to read current GfxDevice renderer");
        return;
    }
    if (*renderer != kGfxRendererDirect3D12) return;

    const PromoteResult res = TryPromoteD3D11Variant(computeShader);
    if (res.status == PromoteStatus::Fault) {
        DisableCompatSilently(L"ComputeShader variant layout mismatch or memory fault");
        return;
    }
    if (res.status != PromoteStatus::Promoted) return;

    const int mappedIndex = mappedCount.fetch_add(1, std::memory_order_relaxed) + 1;
    if (mappedIndex <= kMaxLoggedMappings) {
        log_write<kLog>(
            L"[d3d12] Mapped ComputeShader D3D11->D3D12 variant #{}: cs={:p}, kernels={}\n", mappedIndex, computeShader,
            res.kernels
        );
    }
}

void* FindOrCreatePlatformVariant_Hook(void* computeShader) {
    if (!compatDisabled.load(std::memory_order_acquire) && Config::enabled && Config::D3d12ComputeCompat) {
        MaybePromoteVariant(computeShader);
    }
    return FindOrCreatePlatformVariant_Orig(computeShader);
}

// -------------------- UnityPlayer Signature Scan --------------------

[[nodiscard]] std::span<const uint8_t> FindTextSection(HMODULE module) {
    const auto moduleBase = reinterpret_cast<uintptr_t>(module);
    const auto* dosHeader = reinterpret_cast<const IMAGE_DOS_HEADER*>(moduleBase);
    if (dosHeader->e_magic != IMAGE_DOS_SIGNATURE) return {};

    const auto* ntHeaders = reinterpret_cast<const IMAGE_NT_HEADERS*>(moduleBase + dosHeader->e_lfanew);
    if (ntHeaders->Signature != IMAGE_NT_SIGNATURE) return {};

    const std::span sections{IMAGE_FIRST_SECTION(ntHeaders), ntHeaders->FileHeader.NumberOfSections};
    for (const IMAGE_SECTION_HEADER& section : sections) {
        if (std::memcmp(section.Name, ".text", 5) == 0) {
            return {
                reinterpret_cast<const uint8_t*>(moduleBase + section.VirtualAddress),
                section.Misc.VirtualSize,
            };
        }
    }
    return {};
}

void* ResolveFindOrCreatePlatformVariant() {
    const HMODULE unity = GetModuleHandleW(L"UnityPlayer.dll");
    if (!unity) {
        DisableCompatSilently(L"UnityPlayer.dll not loaded");
        return nullptr;
    }

    // 48 89 5c 24 10 48 89 6c 24 18 48 89 74 24 20 57 41 54 41 56
    // 48 83 ec 70 45 33 e4 4c 8b f1 41 8b dc e8 ?? ?? ?? ?? 8b a8 84 1e 00 00
    constexpr std::array<uint8_t, 34> kProloguePrefix = {
        0x48, 0x89, 0x5C, 0x24, 0x10, 0x48, 0x89, 0x6C, 0x24, 0x18, 0x48, 0x89, 0x74, 0x24, 0x20, 0x57, 0x41,
        0x54, 0x41, 0x56, 0x48, 0x83, 0xEC, 0x70, 0x45, 0x33, 0xE4, 0x4C, 0x8B, 0xF1, 0x41, 0x8B, 0xDC, 0xE8,
    };
    constexpr size_t kCallDispOffset = kProloguePrefix.size();
    constexpr size_t kMovRendererOffset = kCallDispOffset + 4;
    constexpr std::array<uint8_t, 2> kMovRendererOpcode = {0x8B, 0xA8};
    constexpr size_t kPatternTotalLen = kMovRendererOffset + 6;

    const std::span textSection = FindTextSection(unity);
    if (textSection.size() < kPatternTotalLen) {
        DisableCompatSilently(L"UnityPlayer.dll .text section unavailable for signature scan");
        return nullptr;
    }

    const size_t scanLimit = textSection.size() - kPatternTotalLen;
    for (size_t offset = 0; offset < scanLimit; ++offset) {
        const uint8_t* const candidate = textSection.data() + offset;
        if (*candidate != kProloguePrefix[0]) continue;
        if (std::memcmp(candidate, kProloguePrefix.data(), kProloguePrefix.size()) != 0) continue;
        if (std::memcmp(candidate + kMovRendererOffset, kMovRendererOpcode.data(), kMovRendererOpcode.size()) != 0) {
            continue;
        }

        int32_t callDisp = 0;
        std::memcpy(&callDisp, candidate + kCallDispOffset, sizeof(callDisp));
        uint32_t rendererOff = 0;
        std::memcpy(&rendererOff, candidate + kMovRendererOffset + 2, sizeof(rendererOff));
        if (rendererOff == 0 || rendererOff > kMaxSaneRendererOffset) continue;

        const uintptr_t fnAddr = reinterpret_cast<uintptr_t>(candidate);
        const uintptr_t getGfxAddr = fnAddr + kCallDispOffset + 4 + static_cast<intptr_t>(callDisp);
        getGfxDevice = reinterpret_cast<GetGfxDeviceFn>(getGfxAddr);
        gfxDeviceRendererOffset = rendererOff;

        log_write<kLog>(
            L"[d3d12] Resolved ComputeShader::FindOrCreatePlatformVariant @ {:p} "
            L"(GetGfxDevice={:p}, rendererOff=0x{:x})\n",
            static_cast<const void*>(candidate), reinterpret_cast<void*>(getGfxAddr), rendererOff
        );
        return const_cast<uint8_t*>(candidate);
    }

    DisableCompatSilently(L"ComputeShader::FindOrCreatePlatformVariant signature not found");
    return nullptr;
}

void InstallComputeCompatHook() {
    if (installAttempted.exchange(true, std::memory_order_acq_rel)) return;
    if (!Config::enabled || !Config::D3d12ComputeCompat) return;

    void* const target = ResolveFindOrCreatePlatformVariant();
    if (!target) return;

    if (const MH_STATUS createStatus = MH_CreateHook(
            target, reinterpret_cast<void*>(FindOrCreatePlatformVariant_Hook),
            reinterpret_cast<void**>(&FindOrCreatePlatformVariant_Orig)
        );
        createStatus != MH_OK) {
        log_write<kLog>(L"[d3d12] MH_CreateHook failed: {}\n", std::to_underlying(createStatus));
        DisableCompatSilently(L"MH_CreateHook failed");
        return;
    }

    if (const MH_STATUS enableStatus = MH_EnableHook(target); enableStatus != MH_OK) {
        MH_RemoveHook(target);
        log_write<kLog>(L"[d3d12] MH_EnableHook failed: {}\n", std::to_underlying(enableStatus));
        DisableCompatSilently(L"MH_EnableHook failed");
    }
}

const bool regWindowAttached = [] {
    HookEngine::AddWindowAttachedSink(InstallComputeCompatHook);
    return true;
}();

} // namespace
