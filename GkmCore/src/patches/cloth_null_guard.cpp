/**
 * @file cloth_null_guard.cpp
 * @brief Silent crash guard for Unity 6000.0.77f1 ClothScene::PrepareScene null dereference.
 *
 * In UnityPlayer.dll 6000.0.77f1, ClothScene::PrepareScene (RVA 0xC04740) calls
 * SkinnedMeshRenderer::PrepareSkin (RVA 0x4CFF30) at RVA 0xC04C0F and writes
 * `byte ptr [rax + 0x90]` at RVA 0xC04C17 without checking for nullptr (the only
 * caller of PrepareSkin in UnityPlayer.dll missing a null check).
 *
 * Strictly gates on PE headers and exact instruction bytes before installing a
 * trampoline at RVA 0xC04C14 that skips the null entry, unwinds the pushed
 * ClothSkinningData slot, and resumes the loop cleanup at RVA 0xC04D80.
 */

#include "core/config/main.hpp"
#include "core/hook_registry.hpp"
#include "core/util/log.hpp"
#include "state/lifecycle_state.hpp"

#include <windows.h>
#include <tlhelp32.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace {

// ==================== Constants & Expected Binary Identity ====================

constexpr bool kLog = true;

// UnityPlayer.dll 6000.0.77f1 (88f89d0d8b31)
constexpr DWORD kExpectedTimeDateStamp = 0x6A1FCFAC;
constexpr DWORD kExpectedCheckSum = 0x020C74AC;
constexpr DWORD kExpectedSizeOfImage = 0x021B6000;

constexpr uintptr_t kRvaCallSite = 0x00C04C0F;
constexpr uintptr_t kRvaPatchSite = 0x00C04C14;
constexpr uintptr_t kRvaResumeOk = 0x00C04C1E;
constexpr uintptr_t kRvaResumeSkip = 0x00C04D80;

constexpr uint8_t kExpectedCallAndFault[] = {
    0xE8, 0x1C, 0xB3, 0x8C, 0xFF, // call 0x4cff30 (SkinnedMeshRenderer::PrepareSkin)
    0x4C, 0x8B, 0xE8, // mov r13, rax
    0x44, 0x88, 0xB0, 0x90, 0x00, 0x00, 0x00, // mov byte ptr [rax + 0x90], r14b
    0x48, 0x89, 0x03, // mov qword ptr [rbx], rax
};
constexpr uint8_t kExpectedCleanupCall[] = {
    0xE8, 0x4B, 0x50, 0x50, 0xFF, // call 0x109dd0 (StringStorageDefault<char>::deallocate)
};

constexpr size_t kPatchLength = 10; // 0xC04C14..0xC04C1E

// ==================== Internal State ====================

void* stubPage = nullptr;
std::atomic<uint64_t> nullHitCount{0};

// ==================== SEH Field Readers ====================

template <typename T> bool TryReadSeh(const void* base, size_t offset, T& out) {
    if (!base) return false;
    __try {
        out = *reinterpret_cast<const T*>(static_cast<const std::byte*>(base) + offset);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

const char* ClassifyReason(
    bool hasMesh, uintptr_t mesh,
    bool hasShared, uintptr_t shared,
    uintptr_t sharedE0, uintptr_t sharedA0, uint32_t shared78) {
    if (hasMesh && mesh == 0) return "MESH_NULL";
    if (hasMesh && hasShared && shared == 0) return "SHARED_NULL";
    if (hasShared && shared != 0) {
        if (sharedE0 == 0) return "SHARED_E0_NULL";
        if (sharedA0 == 0) return "SHARED_A0_NULL";
        if (shared78 == 0) return "SHARED_78_ZERO";
    }
    return "DEEP_RETURN";
}

void LogNullPrepareSkin(void* smr, void* rootBone, void* clothScene, void* sceneObject) noexcept {
    constexpr uint64_t kMaxDetailedLogs = 8;
    constexpr uint64_t kMaxFlushedLogs = 4;
    constexpr uint64_t kPeriodicLogStride = 500;

    const uint64_t hit = nullHitCount.fetch_add(1, std::memory_order_relaxed) + 1;
    if (hit > kMaxDetailedLogs && (hit % kPeriodicLogStride) != 0) {
        return;
    }

    uint32_t instanceId = 0;
    uintptr_t mesh = 0;
    uintptr_t shared = 0;
    uintptr_t sharedE0 = 0;
    uintptr_t sharedA0 = 0;
    uint32_t shared78 = 0;
    int32_t shared100 = 0;
    uintptr_t clothComp = 0;
    uint64_t skinVecSize = 0;

    const bool hasInst = TryReadSeh(smr, 0x08, instanceId);
    const bool hasMesh = TryReadSeh(smr, 0x1D8, mesh);
    bool hasShared = false;
    if (hasMesh && mesh != 0) {
        hasShared = TryReadSeh(reinterpret_cast<const void*>(mesh), 0x28, shared);
        if (hasShared && shared != 0) {
            TryReadSeh(reinterpret_cast<const void*>(shared), 0xE0, sharedE0);
            TryReadSeh(reinterpret_cast<const void*>(shared), 0xA0, sharedA0);
            TryReadSeh(reinterpret_cast<const void*>(shared), 0x78, shared78);
            TryReadSeh(reinterpret_cast<const void*>(shared), 0x100, shared100);
        }
    }

    TryReadSeh(sceneObject, 0x00, clothComp);
    TryReadSeh(clothScene, 0x10, skinVecSize);

    const intptr_t smrMinusRoot =
        reinterpret_cast<intptr_t>(smr) - reinterpret_cast<intptr_t>(rootBone);
    const char* reason = ClassifyReason(hasMesh, mesh, hasShared, shared, sharedE0, sharedA0, shared78);

    try {
        log_write<kLog>(
            "[cloth_guard] Prevented PrepareScene AV #{} reason={} | smr={:p} inst={} root={:p} diff=0x{:x} | "
            "mesh=0x{:x} shared=0x{:x} (+e0=0x{:x} +a0=0x{:x} +78={} +100={}) | "
            "cloth=0x{:x} vecSize={} | adv={} live={} advSession={}\n",
            hit, reason, smr, hasInst ? static_cast<int32_t>(instanceId) : 0, rootBone, smrMinusRoot,
            mesh, shared, sharedE0, sharedA0, shared78, shared100,
            clothComp, skinVecSize,
            static_cast<int>(LifecycleState::IsAdvActive()),
            static_cast<int>(LifecycleState::IsLiveActive()),
            LifecycleState::GetAdvSession()
        );
        if (hit <= kMaxFlushedLogs) {
            log_flush();
        }
    } catch (...) {
        // Never unwind across the hand-written trampoline without .pdata unwind info.
    }
}

// ==================== Trampoline Builder & Installer ====================

bool VerifyUnityPlayer(uintptr_t base) {
    if (!base) return false;
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return false;

    if (nt->FileHeader.TimeDateStamp != kExpectedTimeDateStamp ||
        nt->OptionalHeader.CheckSum != kExpectedCheckSum ||
        nt->OptionalHeader.SizeOfImage != kExpectedSizeOfImage) {
        log_write<kLog>(
            "[cloth_guard] UnityPlayer PE mismatch (ts=0x{:x} cs=0x{:x} size=0x{:x}), skipped\n",
            nt->FileHeader.TimeDateStamp, nt->OptionalHeader.CheckSum, nt->OptionalHeader.SizeOfImage
        );
        return false;
    }

    if (std::memcmp(reinterpret_cast<const void*>(base + kRvaCallSite), kExpectedCallAndFault,
                    sizeof(kExpectedCallAndFault)) != 0 ||
        std::memcmp(reinterpret_cast<const void*>(base + kRvaResumeSkip), kExpectedCleanupCall,
                    sizeof(kExpectedCleanupCall)) != 0) {
        log_write<kLog>("[cloth_guard] PrepareScene code signature mismatch, skipped\n");
        return false;
    }
    return true;
}

void* AllocExecutableNear(uintptr_t origin, size_t size) {
    constexpr uintptr_t kMaxRelJumpRange = 0x70000000;

    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    const uintptr_t sysMin = reinterpret_cast<uintptr_t>(si.lpMinimumApplicationAddress);
    const uintptr_t sysMax = reinterpret_cast<uintptr_t>(si.lpMaximumApplicationAddress);
    const uintptr_t minAddr = (origin > kMaxRelJumpRange) ? std::max(sysMin, origin - kMaxRelJumpRange) : sysMin;
    const uintptr_t maxAddr = (sysMax > kMaxRelJumpRange && origin < sysMax - kMaxRelJumpRange)
        ? std::min(sysMax, origin + kMaxRelJumpRange)
        : sysMax;
    const uintptr_t gran = si.dwAllocationGranularity ? si.dwAllocationGranularity : 0x10000;

    uintptr_t cursor = minAddr;
    while (cursor < maxAddr) {
        MEMORY_BASIC_INFORMATION mbi{};
        if (VirtualQuery(reinterpret_cast<void*>(cursor), &mbi, sizeof(mbi)) == 0 || mbi.RegionSize == 0) {
            break;
        }
        if (mbi.State == MEM_FREE) {
            const uintptr_t regionStart = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
            const uintptr_t regionEnd = regionStart + mbi.RegionSize;
            const uintptr_t aligned = (regionStart + gran - 1) & ~(gran - 1);
            if (aligned >= minAddr && aligned + size <= regionEnd && aligned + size <= maxAddr) {
                if (void* mem = VirtualAlloc(
                        reinterpret_cast<void*>(aligned), size, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE
                    )) {
                    return mem;
                }
            }
        }
        const uintptr_t next = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
        if (next <= cursor) break;
        cursor = next;
    }
    return nullptr;
}

bool TrySuspendOtherThreads(uintptr_t patchStart, uintptr_t patchEnd, std::vector<HANDLE>& suspended) {
    suspended.clear();
    // Pre-reserve outside suspension so push_back never acquires the heap lock.
    constexpr size_t kMaxThreads = 1024;
    suspended.reserve(kMaxThreads);

    const DWORD pid = GetCurrentProcessId();
    const DWORD tid = GetCurrentThreadId();
    const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;

    THREADENTRY32 te{};
    te.dwSize = sizeof(te);
    if (Thread32First(snap, &te)) {
        do {
            if (te.dwSize < FIELD_OFFSET(THREADENTRY32, th32OwnerProcessID) + sizeof(te.th32OwnerProcessID)) continue;
            if (te.th32OwnerProcessID != pid || te.th32ThreadID == tid) continue;
            if (suspended.size() >= kMaxThreads) break;
            HANDLE hThread = OpenThread(
                THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, te.th32ThreadID);
            if (!hThread) continue;
            if (SuspendThread(hThread) == static_cast<DWORD>(-1)) {
                CloseHandle(hThread);
                continue;
            }
            CONTEXT ctx{};
            ctx.ContextFlags = CONTEXT_CONTROL;
            if (GetThreadContext(hThread, &ctx) && ctx.Rip >= patchStart && ctx.Rip < patchEnd) {
                ResumeThread(hThread);
                CloseHandle(hThread);
                for (HANDLE prev : suspended) {
                    ResumeThread(prev);
                    CloseHandle(prev);
                }
                suspended.clear();
                CloseHandle(snap);
                return false;
            }
            suspended.push_back(hThread);
        } while (Thread32Next(snap, &te));
    }
    CloseHandle(snap);
    return true;
}

void ResumeAndCloseThreads(std::vector<HANDLE>& threads) {
    for (HANDLE h : threads) {
        ResumeThread(h);
        CloseHandle(h);
    }
    threads.clear();
}

void BuildTrampoline(uint8_t* dst, uintptr_t resumeOk, uintptr_t resumeSkip, uintptr_t logFn) {
    uint8_t code[0x78];
    std::memset(code, 0x90, sizeof(code));

    static constexpr uint8_t body[] = {
        // 0x00: fast path check
        0x48, 0x85, 0xC0,                         // test rax, rax
        0x74, 0x11,                               // jz   0x16 (slow_path)
        // 0x05: original instructions
        0x4C, 0x8B, 0xE8,                         // mov  r13, rax
        0x44, 0x88, 0xB0, 0x90, 0x00, 0x00, 0x00, // mov  byte ptr [rax + 0x90], r14b
        // 0x0F: jmp qword ptr [rip + 0x53] -> 0x68 (resumeOk)
        0xFF, 0x25, 0x53, 0x00, 0x00, 0x00,
        // 0x15: pad
        0x90,
        // 0x16: slow_path — save volatile regs (rsp is 16-byte aligned on entry)
        0x50,                                     // push rax
        0x51,                                     // push rcx
        0x52,                                     // push rdx
        0x41, 0x50,                               // push r8
        0x41, 0x51,                               // push r9
        0x41, 0x52,                               // push r10
        0x41, 0x53,                               // push r11
        0x48, 0x83, 0xEC, 0x28,                   // sub  rsp, 0x28 (32B shadow + 8B align)
        0x4C, 0x89, 0xF9,                         // mov  rcx, r15 (SkinnedMeshRenderer*)
        0x4C, 0x89, 0xE2,                         // mov  rdx, r12 (rootBone Transform*)
        0x49, 0x89, 0xF8,                         // mov  r8,  rdi (ClothScene*)
        0x49, 0x89, 0xF1,                         // mov  r9,  rsi (SceneObject*)
        0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0,       // mov  rax, imm64 (logFn @ 0x33)
        0xFF, 0xD0,                               // call rax
        0x48, 0x83, 0xC4, 0x28,                   // add  rsp, 0x28
        0x41, 0x5B,                               // pop  r11
        0x41, 0x5A,                               // pop  r10
        0x41, 0x59,                               // pop  r9
        0x41, 0x58,                               // pop  r8
        0x5A,                                     // pop  rdx
        0x59,                                     // pop  rcx
        0x58,                                     // pop  rax
        // 0x4C: undo ClothSkinningData vector push from 0xC04B9D
        0x48, 0x83, 0x7F, 0x10, 0x00,             // cmp  qword ptr [rdi + 0x10], 0
        0x74, 0x04,                               // je   0x57
        0x48, 0xFF, 0x4F, 0x10,                   // dec  qword ptr [rdi + 0x10]
        // 0x57: restore cleanup arg and jump to 0xC04D80
        0x48, 0x8D, 0x4D, 0xE8,                   // lea  rcx, [rbp - 0x18]
        // 0x5B: jmp qword ptr [rip + 0x0F] -> 0x70 (resumeSkip)
        0xFF, 0x25, 0x0F, 0x00, 0x00, 0x00,
    };
    static_assert(sizeof(body) == 0x61);
    std::memcpy(code, body, sizeof(body));
    std::memcpy(code + 0x33, &logFn, sizeof(logFn));
    std::memcpy(code + 0x68, &resumeOk, sizeof(resumeOk));
    std::memcpy(code + 0x70, &resumeSkip, sizeof(resumeSkip));
    std::memcpy(dst, code, sizeof(code));
}

void InstallClothNullGuard() {
    if (!Config::enabled) return;

    const HMODULE unityPlayer = GetModuleHandleW(L"UnityPlayer.dll");
    const auto base = reinterpret_cast<uintptr_t>(unityPlayer);
    if (!VerifyUnityPlayer(base)) return;

    const uintptr_t patchAddr = base + kRvaPatchSite;
    const uintptr_t resumeOk = base + kRvaResumeOk;
    const uintptr_t resumeSkip = base + kRvaResumeSkip;

    void* page = AllocExecutableNear(patchAddr + 5, 0x1000);
    if (!page) {
        log_write<kLog>("[cloth_guard] Failed to allocate trampoline within +-1.75GB of UnityPlayer\n");
        return;
    }

    const intptr_t rel = reinterpret_cast<intptr_t>(page) - static_cast<intptr_t>(patchAddr + 5);
    if (rel < INT32_MIN || rel > INT32_MAX) {
        VirtualFree(page, 0, MEM_RELEASE);
        log_write<kLog>("[cloth_guard] Trampoline out of rel32 range\n");
        return;
    }

    BuildTrampoline(static_cast<uint8_t*>(page), resumeOk, resumeSkip,
                    reinterpret_cast<uintptr_t>(&LogNullPrepareSkin));

    DWORD oldStubProtect = 0;
    VirtualProtect(page, 0x1000, PAGE_EXECUTE_READ, &oldStubProtect);
    FlushInstructionCache(GetCurrentProcess(), page, 0x1000);

    uint8_t patchBytes[kPatchLength];
    std::memset(patchBytes, 0x90, sizeof(patchBytes));
    patchBytes[0] = 0xE9; // jmp rel32
    const int32_t rel32 = static_cast<int32_t>(rel);
    std::memcpy(patchBytes + 1, &rel32, sizeof(rel32));

    std::vector<HANDLE> suspended;
    if (!TrySuspendOtherThreads(patchAddr, patchAddr + kPatchLength, suspended)) {
        VirtualFree(page, 0, MEM_RELEASE);
        log_write<kLog>("[cloth_guard] Failed to safely suspend threads for patch, skipped\n");
        return;
    }

    DWORD oldProtect = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(patchAddr), kPatchLength, PAGE_EXECUTE_READWRITE, &oldProtect)) {
        ResumeAndCloseThreads(suspended);
        VirtualFree(page, 0, MEM_RELEASE);
        log_write<kLog>("[cloth_guard] VirtualProtect failed: {}\n", GetLastError());
        return;
    }

    std::memcpy(reinterpret_cast<void*>(patchAddr), patchBytes, sizeof(patchBytes));
    VirtualProtect(reinterpret_cast<void*>(patchAddr), kPatchLength, oldProtect, &oldProtect);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(patchAddr), kPatchLength);
    ResumeAndCloseThreads(suspended);

    stubPage = page;
    log_write<kLog>(
        "[cloth_guard] Installed PrepareScene null guard at {:p} -> stub {:p}\n",
        reinterpret_cast<void*>(patchAddr), stubPage
    );
}

AutoInit _initClothNullGuard{&InstallClothNullGuard};

} // namespace
