/**
 * @file gc_guard.cpp
 * @brief Exception-hardened IL2CPP liveness calculation and GC traversal defense.
 *
 * Protects Unity's background AssetGarbageCollectorHelper against dangling or truncated
 * object references (such as stale Timeline clip markers or unmapped memory pointers)
 * by intercepting AddProcessObject and liveness root calculation with SEH guards.
 */

#include "core/hook_registry.hpp"
#include "core/util/log.hpp"
#include "core/util/platform.hpp"

#include <windows.h>
#include <cstdint>
#include <cstring>
#include <optional>

namespace {

// ==================== Constants & Types ====================

constexpr uint8_t kAddProcessObjectPrologue[] = {
    0x48, 0x89, 0x5c, 0x24, 0x08, // mov qword ptr [rsp + 8], rbx
    0x48, 0x89, 0x74, 0x24, 0x10, // mov qword ptr [rsp + 0x10], rsi
    0x57, // push rdi
    0x48, 0x83, 0xec, 0x20, // sub rsp, 0x20
};

// ==================== Hook Declarations & Orig ====================

bool AddProcessObject_Hook(void* object, void* state);
decltype(&AddProcessObject_Hook) AddProcessObject_Orig = nullptr;

void LivenessFromRoot_Hook(void* root, void* state);
decltype(&LivenessFromRoot_Hook) LivenessFromRoot_Orig = nullptr;

void LivenessFromStatics_Hook(void* state);
decltype(&LivenessFromStatics_Hook) LivenessFromStatics_Orig = nullptr;

void* ResolveLivenessRoot();
void* ResolveLivenessStatics();
void* ResolveAddProcessObject();

// ==================== Auto Registration ====================

AutoHookNative _regLivenessRoot{
    "il2cpp_unity_liveness_calculation_from_root", NativeHookPhase::Deferred, &ResolveLivenessRoot,
    LivenessFromRoot_Hook, &LivenessFromRoot_Orig
};

AutoHookNative _regLivenessStatics{
    "il2cpp_unity_liveness_calculation_from_statics", NativeHookPhase::Deferred, &ResolveLivenessStatics,
    LivenessFromStatics_Hook, &LivenessFromStatics_Orig
};

AutoHookNative _regAddProcessObject{
    "AddProcessObject", NativeHookPhase::Deferred, &ResolveAddProcessObject, AddProcessObject_Hook,
    &AddProcessObject_Orig
};

// ==================== Implementation & Slices ====================

// -------------------- SEH Hook Wrappers --------------------

// Trivial std::optional<bool> return avoids MSVC C2712 unwinding inside __try.
std::optional<bool> TryAddProcessObject(void* object, void* state) {
    __try {
        return AddProcessObject_Orig(object, state);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return std::nullopt;
    }
}

bool TryLivenessFromRoot(void* root, void* state) {
    __try {
        LivenessFromRoot_Orig(root, state);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool TryLivenessFromStatics(void* state) {
    __try {
        LivenessFromStatics_Orig(state);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool AddProcessObject_Hook(void* object, void* state) {
    if (!object) return false;
    if (const auto result = TryAddProcessObject(object, state)) {
        return *result;
    }
    log_write<true>(L"[gc] Suppressed Access Violation in AddProcessObject({:p})\n", object);
    return false;
}

void LivenessFromRoot_Hook(void* root, void* state) {
    if (!root) return;
    if (!TryLivenessFromRoot(root, state)) {
        log_write<true>(L"[gc] Suppressed Access Violation in liveness_calculation_from_root({:p})\n", root);
    }
}

void LivenessFromStatics_Hook(void* state) {
    if (!TryLivenessFromStatics(state)) {
        log_write<true>(L"[gc] Suppressed Access Violation in liveness_calculation_from_statics\n");
    }
}

// -------------------- Symbol Resolution --------------------

// Scans GameAssembly .text for IL2CPP's GC Mark sequence:
//   f6 01 01    (test byte ptr [rcx], 1)
//   75 ??       (jne ...)
//   48 8b 01    (mov rax, qword ptr [rcx])
//   48 83 e0 fe (and rax, -2)
void* FindAddProcessObject(HMODULE gameAssembly) {
    if (!gameAssembly) return nullptr;

    const auto gaBase = reinterpret_cast<uintptr_t>(gameAssembly);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(gaBase);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return nullptr;

    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(gaBase + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return nullptr;

    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    const uint8_t* textStart = nullptr;
    size_t textSize = 0;

    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++sec) {
        if (std::memcmp(sec->Name, ".text", 5) == 0) {
            textStart = reinterpret_cast<const uint8_t*>(gaBase + sec->VirtualAddress);
            textSize = sec->Misc.VirtualSize;
            break;
        }
    }

    if (!textStart || textSize < 64) {
        textStart = reinterpret_cast<const uint8_t*>(gaBase);
        textSize = nt->OptionalHeader.SizeOfImage;
    }

    constexpr uint8_t kPrefix[] = {0xF6, 0x01, 0x01, 0x75};
    constexpr uint8_t kSuffix[] = {0x48, 0x8B, 0x01, 0x48, 0x83, 0xE0, 0xFE};

    const uint8_t* const textEnd = textStart + textSize - 12;
    for (const uint8_t* p = textStart; p < textEnd; ++p) {
        if (*p != 0xF6) continue;

        if (std::memcmp(p, kPrefix, sizeof(kPrefix)) == 0 && std::memcmp(p + 5, kSuffix, sizeof(kSuffix)) == 0) {
            const uint8_t* const minSearch = (p > textStart + 64) ? (p - 64) : textStart;
            for (const uint8_t* fn = p - 16; fn >= minSearch; --fn) {
                if (std::memcmp(fn, kAddProcessObjectPrologue, sizeof(kAddProcessObjectPrologue)) == 0) {
                    return const_cast<uint8_t*>(fn);
                }
            }
        }
    }

    log_write<true>(L"[gc] AddProcessObject could not be resolved, hook skipped\n");
    return nullptr;
}

void* ResolveGameAssemblyExport(const char* symbol) {
    const HMODULE gameAssembly = GetGameAssembly();
    return gameAssembly ? reinterpret_cast<void*>(GetProcAddress(gameAssembly, symbol)) : nullptr;
}

void* ResolveLivenessRoot() {
    return ResolveGameAssemblyExport("il2cpp_unity_liveness_calculation_from_root");
}

void* ResolveLivenessStatics() {
    return ResolveGameAssemblyExport("il2cpp_unity_liveness_calculation_from_statics");
}

void* ResolveAddProcessObject() {
    return FindAddProcessObject(GetGameAssembly());
}

} // namespace
