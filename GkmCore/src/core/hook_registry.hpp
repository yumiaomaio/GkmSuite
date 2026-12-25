#pragma once

#include "il2cpp/registry.hpp"

#include <cstdint>
#include <expected>
#include <initializer_list>
#include <string>
#include <type_traits>

// DllMain: runs in HookEngine::Init under loader lock (no IL2CPP, window, or LoadLibrary).
// Deferred: runs on the IL2CPP init thread after ResolveAll (code scans / module loads OK).
enum class NativeHookPhase {
    DllMain,
    Deferred,
};

using InitResult = std::expected<void, std::string>;
using InitFn = InitResult (*)();
using VoidInitFn = void (*)();
using NativeResolveFn = void* (*)();

namespace Hooks {
namespace detail {

struct ResolvedHookSpec {
    void** targetSlot;
    void* detour;
    void** originalOut;
    const char* label;
    bool isIcall = false;
};

struct NativeHookSpec {
    const char* name;
    NativeHookPhase phase;
    void* target = nullptr;
    NativeResolveFn resolve = nullptr;
    void* detour = nullptr;
    void** originalOut = nullptr;
};

void RegisterResolvedHook(const ResolvedHookSpec& spec);
void RegisterNativeHook(const NativeHookSpec& spec);
void RegisterInit(InitFn fn);
void RegisterVoidInit(VoidInitFn fn);
[[nodiscard]] InitResult QueueManualHookRaw(void* target, void* detour, void** originalOut, const char* name);

} // namespace detail

[[nodiscard]] bool Initialize();
unsigned int PreallocateNear(void* target, unsigned int blockCount);
[[nodiscard]] int InstallNative(NativeHookPhase phase, const char* onlyName = nullptr);
[[nodiscard]] int InstallDeferred();

} // namespace Hooks

// ==================== Static Registration Handles ====================
// All Auto* objects must have static storage duration.

template <typename Fn> class AutoHookMethod {
public:
    AutoHookMethod(
        const il2cpp::AutoClass* cls, const char* methodName, int exactArgCount, Fn detour, Fn* originalOut,
        uint32_t requiredFlags = 0
    )
        : method_(cls, methodName, exactArgCount, requiredFlags) {
        Hooks::detail::RegisterResolvedHook({
            .targetSlot = &method_.fn,
            .detour = reinterpret_cast<void*>(detour),
            .originalOut = reinterpret_cast<void**>(originalOut),
            .label = methodName,
            .isIcall = false,
        });
    }

    AutoHookMethod(
        const il2cpp::AutoClass* cls, const char* methodName, std::initializer_list<const char*> argTypes, Fn detour,
        Fn* originalOut, uint32_t requiredFlags = 0
    )
        : method_(cls, methodName, argTypes, requiredFlags) {
        Hooks::detail::RegisterResolvedHook({
            .targetSlot = &method_.fn,
            .detour = reinterpret_cast<void*>(detour),
            .originalOut = reinterpret_cast<void**>(originalOut),
            .label = methodName,
            .isIcall = false,
        });
    }

    AutoHookMethod(const AutoHookMethod&) = delete;
    AutoHookMethod& operator=(const AutoHookMethod&) = delete;
    AutoHookMethod(AutoHookMethod&&) = delete;
    AutoHookMethod& operator=(AutoHookMethod&&) = delete;

    explicit operator bool() const { return static_cast<bool>(method_); }

private:
    il2cpp::AutoMethod<Fn> method_;
};

class AutoHookIcall {
public:
    template <typename Fn> AutoHookIcall(const char* signature, Fn detour, Fn* originalOut) : icall_(signature) {
        Hooks::detail::RegisterResolvedHook({
            .targetSlot = &icall_.fn,
            .detour = reinterpret_cast<void*>(detour),
            .originalOut = reinterpret_cast<void**>(originalOut),
            .label = signature,
            .isIcall = true,
        });
    }

    AutoHookIcall(const AutoHookIcall&) = delete;
    AutoHookIcall& operator=(const AutoHookIcall&) = delete;
    AutoHookIcall(AutoHookIcall&&) = delete;
    AutoHookIcall& operator=(AutoHookIcall&&) = delete;

    explicit operator bool() const { return static_cast<bool>(icall_); }

private:
    il2cpp::AutoIcall<> icall_;
};

class AutoHookNative {
public:
    template <typename Fn>
        requires(!std::is_same_v<Fn, void*>) && (!std::is_same_v<Fn, NativeResolveFn>)
    AutoHookNative(const char* name, NativeHookPhase phase, Fn target, Fn detour, Fn* originalOut) {
        Hooks::detail::RegisterNativeHook({
            .name = name,
            .phase = phase,
            .target = reinterpret_cast<void*>(target),
            .detour = reinterpret_cast<void*>(detour),
            .originalOut = reinterpret_cast<void**>(originalOut),
        });
    }

    template <typename Fn>
    AutoHookNative(const char* name, NativeHookPhase phase, void* target, Fn detour, Fn* originalOut) {
        Hooks::detail::RegisterNativeHook({
            .name = name,
            .phase = phase,
            .target = target,
            .detour = reinterpret_cast<void*>(detour),
            .originalOut = reinterpret_cast<void**>(originalOut),
        });
    }

    template <typename Fn>
    AutoHookNative(const char* name, NativeHookPhase phase, NativeResolveFn resolve, Fn detour, Fn* originalOut) {
        Hooks::detail::RegisterNativeHook({
            .name = name,
            .phase = phase,
            .resolve = resolve,
            .detour = reinterpret_cast<void*>(detour),
            .originalOut = reinterpret_cast<void**>(originalOut),
        });
    }

    AutoHookNative(const AutoHookNative&) = delete;
    AutoHookNative& operator=(const AutoHookNative&) = delete;
    AutoHookNative(AutoHookNative&&) = delete;
    AutoHookNative& operator=(AutoHookNative&&) = delete;
};

// Runs in Hooks::InstallDeferred (IL2CPP init thread), before FreezeEvents.
class AutoInit {
public:
    explicit AutoInit(InitFn fn) { Hooks::detail::RegisterInit(fn); }

    explicit AutoInit(VoidInitFn fn) { Hooks::detail::RegisterVoidInit(fn); }

    AutoInit(const AutoInit&) = delete;
    AutoInit& operator=(const AutoInit&) = delete;
    AutoInit(AutoInit&&) = delete;
    AutoInit& operator=(AutoInit&&) = delete;
};

// Call from AutoInit to install dynamically resolved hooks with duplicate-target tracking.
template <typename Fn>
[[nodiscard]] InitResult QueueManualHook(void* target, Fn detour, Fn* originalOut, const char* name = nullptr) {
    return Hooks::detail::QueueManualHookRaw(
        target, reinterpret_cast<void*>(detour), reinterpret_cast<void**>(originalOut), name
    );
}
