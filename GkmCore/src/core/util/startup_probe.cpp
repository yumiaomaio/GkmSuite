/**
 * @file startup_probe.cpp
 * @brief One-shot IL2CPP startup probe for detecting blocked WndProc attachment.
 *
 * Key Mechanisms:
 * - Two-Stage One-Shot Probe: Arms il2cpp_init on GameAssembly load, then hooks
 *   SceneManager.Internal_SceneLoaded without touching global il2cpp::ResolveAll queues.
 * - Conflict Yield: If scenes advance past Splash/Boot before SetWindowLongPtrW triggers,
 *   logs diagnostics, disarms all hooks without attaching, and notifies the user.
 */

#include "core/util/startup_probe.hpp"

#include "core/config/main.hpp"
#include "core/util/event.hpp"
#include "core/util/lang.hpp"
#include "core/util/log.hpp"
#include "core/util/platform.hpp"
#include "il2cpp/types.hpp"
#include "view/dialog/notify_dialog.hpp"

#include <minhook.h>
#include <windows.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string_view>
#include <utility>

namespace StartupProbe {
namespace {

// ==================== Constants & Types ====================

constexpr bool kLog = true;

enum class ProbeState : uint8_t { Idle, Armed, Attached, Aborted };

// ==================== Internal State ====================

std::atomic<ProbeState> probeState{ProbeState::Idle};
std::atomic<bool> il2cppProbeDone{false};
std::atomic<int> probeSceneLoads{0};

std::mutex hookMutex;
void* il2cppInitTarget = nullptr;
void* sceneLoadedProbeTarget = nullptr;
il2cpp::String* (*probeSceneGetName)(int* sceneHandle, const MethodInfo* method) = nullptr;

// ==================== Hook Declarations & Orig ====================

int Il2cppInitProbe_Hook(const char* domainName);
decltype(&Il2cppInitProbe_Hook) Il2cppInitProbe_Orig = nullptr;

void SceneLoadedProbe_Hook(int sceneHandle, int loadSceneMode, const MethodInfo* method);
decltype(&SceneLoadedProbe_Hook) SceneLoadedProbe_Orig = nullptr;

// ==================== Implementation & Slices ====================

// -------------------- Probe Cleanup & Diagnostics --------------------

void DisarmTargetLocked(void*& targetSlot) {
    void* const target = std::exchange(targetSlot, nullptr);
    if (!target) return;
    MH_RemoveHook(target);
}

void DisarmAllTargets() {
    std::scoped_lock lock(hookMutex);
    DisarmTargetLocked(il2cppInitTarget);
    DisarmTargetLocked(sceneLoadedProbeTarget);
}

HWND FindUnityWindowForCurrentPid() {
    struct SearchState {
        DWORD pid;
        HWND found = nullptr;
    } state{.pid = GetCurrentProcessId()};

    EnumWindows(
        [](HWND hwnd, LPARAM lParam) -> BOOL {
            auto* st = reinterpret_cast<SearchState*>(lParam);
            DWORD winPid = 0;
            GetWindowThreadProcessId(hwnd, &winPid);
            if (winPid != st->pid) return TRUE;
            wchar_t cls[64]{};
            if (GetClassNameW(hwnd, cls, static_cast<int>(std::size(cls))) > 0 &&
                std::wstring_view(cls) == L"UnityWndClass") {
                st->found = hwnd;
                if (IsWindowVisible(hwnd)) return FALSE;
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&state)
    );
    return state.found;
}

void LogModuleForAddress(const wchar_t* label, const void* addr) {
    if (!addr) return;
    HMODULE mod = nullptr;
    if (!GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            static_cast<LPCWSTR>(addr), &mod
        ) ||
        !mod) {
        return;
    }
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(mod, path, MAX_PATH);
    log_write<kLog>(L"[probe] {}={:p} module='{}'\n", label, addr, path);
}

void LogConflictDiagnostics(HWND unityHwnd) {
    if (unityHwnd) {
        const auto wndProc = reinterpret_cast<void*>(GetWindowLongPtrW(unityHwnd, GWLP_WNDPROC));
        LogModuleForAddress(L"UnityWndClass WndProc", wndProc);
    }
    if (const HMODULE verMod = GetModuleHandleW(L"version.dll")) {
        wchar_t path[MAX_PATH]{};
        GetModuleFileNameW(verMod, path, MAX_PATH);
        log_write<kLog>(L"[probe] loaded version.dll='{}'\n", path);
    }
}

// -------------------- SceneLoaded Probe --------------------

void* FindProbeMethod(
    il2cpp::Class* klass, const char* methodName, int paramCount, bool requireStatic,
    MethodInfo* (*getMethods)(il2cpp::Class*, void**), const char* (*getName)(const MethodInfo*),
    uint32_t (*getFlags)(const MethodInfo*, uint32_t*), int32_t (*getParamCount)(const MethodInfo*)
) {
    if (!klass) return nullptr;
    void* iter = nullptr;
    while (MethodInfo* method = getMethods(klass, &iter)) {
        const char* name = getName(method);
        if (!name || std::string_view(name) != methodName) continue;
        const bool isStatic = (getFlags(method, nullptr) & il2cpp::kStaticFlag) != 0;
        if (isStatic != requireStatic) continue;
        if (getParamCount(method) != paramCount) continue;
        return *reinterpret_cast<void* const*>(method);
    }
    return nullptr;
}

void ArmSceneLoadedProbe(HMODULE gameAssembly) {
    if (!gameAssembly || probeState.load(std::memory_order_acquire) != ProbeState::Armed) return;

    const auto domainGet = reinterpret_cast<il2cpp::Domain* (*)()>(GetProcAddress(gameAssembly, "il2cpp_domain_get"));
    const auto getAssemblies = reinterpret_cast<il2cpp::Assembly** (*)(il2cpp::Domain*, size_t*)>(
        GetProcAddress(gameAssembly, "il2cpp_domain_get_assemblies")
    );
    const auto assemblyImage =
        reinterpret_cast<il2cpp::Image* (*)(il2cpp::Assembly*)>(GetProcAddress(gameAssembly, "il2cpp_assembly_get_image"));
    const auto imageName =
        reinterpret_cast<const char* (*)(il2cpp::Image*)>(GetProcAddress(gameAssembly, "il2cpp_image_get_name"));
    const auto classFromName = reinterpret_cast<il2cpp::Class* (*)(il2cpp::Image*, const char*, const char*)>(
        GetProcAddress(gameAssembly, "il2cpp_class_from_name")
    );
    const auto getMethods = reinterpret_cast<MethodInfo* (*)(il2cpp::Class*, void**)>(
        GetProcAddress(gameAssembly, "il2cpp_class_get_methods")
    );
    const auto methodName =
        reinterpret_cast<const char* (*)(const MethodInfo*)>(GetProcAddress(gameAssembly, "il2cpp_method_get_name"));
    const auto methodFlags = reinterpret_cast<uint32_t (*)(const MethodInfo*, uint32_t*)>(
        GetProcAddress(gameAssembly, "il2cpp_method_get_flags")
    );
    const auto methodParamCount = reinterpret_cast<int32_t (*)(const MethodInfo*)>(
        GetProcAddress(gameAssembly, "il2cpp_method_get_param_count")
    );

    if (!domainGet || !getAssemblies || !assemblyImage || !imageName || !classFromName || !getMethods ||
        !methodName || !methodFlags || !methodParamCount) {
        log_write<kLog>(L"[probe] Missing IL2CPP exports; SceneLoaded probe skipped\n");
        return;
    }

    il2cpp::Domain* const domain = domainGet();
    if (!domain) return;

    size_t count = 0;
    il2cpp::Assembly** const assemblies = getAssemblies(domain, &count);
    il2cpp::Image* coreImage = nullptr;
    for (size_t i = 0; i < count; ++i) {
        if (!assemblies[i]) continue;
        il2cpp::Image* const img = assemblyImage(assemblies[i]);
        const char* raw = img ? imageName(img) : nullptr;
        if (!raw) continue;
        std::string_view name(raw);
        if (name.ends_with(".dll")) name.remove_suffix(4);
        if (name == "UnityEngine.CoreModule") {
            coreImage = img;
            break;
        }
    }
    if (!coreImage) {
        log_write<kLog>(L"[probe] UnityEngine.CoreModule image not found; SceneLoaded probe skipped\n");
        return;
    }

    il2cpp::Class* const sceneMgrCls = classFromName(coreImage, "UnityEngine.SceneManagement", "SceneManager");
    il2cpp::Class* const sceneCls = classFromName(coreImage, "UnityEngine.SceneManagement", "Scene");
    void* const sceneLoadedTarget = FindProbeMethod(
        sceneMgrCls, "Internal_SceneLoaded", 2, true, getMethods, methodName, methodFlags, methodParamCount
    );
    void* const getNamePtr =
        FindProbeMethod(sceneCls, "get_name", 0, false, getMethods, methodName, methodFlags, methodParamCount);
    if (!sceneLoadedTarget || !getNamePtr) {
        log_write<kLog>(L"[probe] SceneManager.Internal_SceneLoaded or Scene.get_name not found; probe skipped\n");
        return;
    }

    std::scoped_lock lock(hookMutex);
    if (sceneLoadedProbeTarget || probeState.load(std::memory_order_acquire) != ProbeState::Armed) return;

    probeSceneGetName = reinterpret_cast<decltype(probeSceneGetName)>(getNamePtr);
    if (MH_CreateHook(
            sceneLoadedTarget, reinterpret_cast<void*>(&SceneLoadedProbe_Hook),
            reinterpret_cast<void**>(&SceneLoadedProbe_Orig)
        ) != MH_OK) {
        log_write<kLog>(L"[probe] MH_CreateHook(Internal_SceneLoaded) failed\n");
        return;
    }
    if (MH_EnableHook(sceneLoadedTarget) != MH_OK) {
        MH_RemoveHook(sceneLoadedTarget);
        log_write<kLog>(L"[probe] MH_EnableHook(Internal_SceneLoaded) failed\n");
        return;
    }
    sceneLoadedProbeTarget = sceneLoadedTarget;
    log_write<kLog>(L"[probe] Armed SceneManager.Internal_SceneLoaded startup probe\n");
}

void SceneLoadedProbe_Hook(int sceneHandle, int loadSceneMode, const MethodInfo* method) {
    SceneLoadedProbe_Orig(sceneHandle, loadSceneMode, method);

    if (probeState.load(std::memory_order_acquire) != ProbeState::Armed) {
        return;
    }

    const int loadCount = ++probeSceneLoads;
    std::wstring_view sceneName;
    if (probeSceneGetName) {
        if (void* const nameStr = probeSceneGetName(&sceneHandle, nullptr)) {
            sceneName = il2cpp::ManagedStringView(nameStr);
        }
    }

    // Wait past the initial Splash/Boot scene so normal AfterSceneLoad window setup has run.
    if (loadCount < 2 || sceneName.empty() || sceneName == L"Boot" || sceneName == L"Splash") {
        return;
    }

    ProbeState expected = ProbeState::Armed;
    if (!probeState.compare_exchange_strong(expected, ProbeState::Aborted, std::memory_order_acq_rel)) {
        return;
    }

    HWND unityHwnd = FindUnityWindowForCurrentPid();
    log_write<kLog>(
        L"[probe] SetWindowLongPtrW(GameAssembly) not triggered by scene '{}' (loads={}) — possible plugin "
        L"conflict, skipping hook attach\n",
        sceneName, loadCount
    );
    LogConflictDiagnostics(unityHwnd);

    // Disable all hooks globally without removing active trampolines from inside our own frame.
    MH_DisableHook(MH_ALL_HOOKS);

    if (unityHwnd && !GetHWnd()) {
        SetHWnd(unityHwnd);
    }
    if (GetHWnd()) {
        NotifyDialog::ShowNotice(Lang::Text::NoticeTitleInitFailed, Lang::Text::NoticePluginConflict, Lang::Text::Ok);
    }
    FreezeEvents();
}

// -------------------- il2cpp_init Probe --------------------

int Il2cppInitProbe_Hook(const char* domainName) {
    const int ret = Il2cppInitProbe_Orig(domainName);

    if (!il2cppProbeDone.exchange(true, std::memory_order_acq_rel) && Config::enabled &&
        probeState.load(std::memory_order_acquire) == ProbeState::Armed) {
        ArmSceneLoadedProbe(GetGameAssembly());
    }
    return ret;
}

} // namespace

// ==================== Public API ====================

void Arm(HMODULE gameAssembly) {
    if (!gameAssembly) return;
    std::scoped_lock lock(hookMutex);
    if (il2cppInitTarget || probeState.load(std::memory_order_acquire) != ProbeState::Idle) {
        return;
    }
    void* const target = reinterpret_cast<void*>(GetProcAddress(gameAssembly, "il2cpp_init"));
    if (!target) {
        log_write<kLog>(L"[probe] il2cpp_init export not found; startup probe skipped\n");
        return;
    }
    if (MH_CreateHook(
            target, reinterpret_cast<void*>(&Il2cppInitProbe_Hook), reinterpret_cast<void**>(&Il2cppInitProbe_Orig)
        ) != MH_OK) {
        log_write<kLog>(L"[probe] MH_CreateHook(il2cpp_init) failed\n");
        return;
    }
    if (MH_EnableHook(target) != MH_OK) {
        MH_RemoveHook(target);
        log_write<kLog>(L"[probe] MH_EnableHook(il2cpp_init) failed\n");
        return;
    }
    il2cppInitTarget = target;
    ProbeState expected = ProbeState::Idle;
    probeState.compare_exchange_strong(expected, ProbeState::Armed, std::memory_order_acq_rel);
    log_write<kLog>(L"[probe] Armed il2cpp_init startup probe\n");
}

bool TryClaimWindowAttach() {
    ProbeState state = probeState.load(std::memory_order_acquire);
    while (state == ProbeState::Idle || state == ProbeState::Armed) {
        if (probeState.compare_exchange_weak(
                state, ProbeState::Attached, std::memory_order_acq_rel, std::memory_order_acquire
            )) {
            DisarmAllTargets();
            return true;
        }
    }
    return state == ProbeState::Attached;
}

void Shutdown(bool isProcessTerminate) {
    if (isProcessTerminate) return;
    DisarmAllTargets();
}

bool IsAborted() {
    return probeState.load(std::memory_order_acquire) == ProbeState::Aborted;
}

} // namespace StartupProbe
