/**
 * @file state_core.cpp
 * @brief Core application state tracking window geometry, physical aspect ratio, and active Unity scenes.
 *
 * Key Mechanisms:
 * - Single Source of Truth for Aspect: Computes physAspect (w / h) and fires OrientChanged
 *   at priority 10 to update layouts before downstream observers.
 * - Lock-Free Scene Tracking: Maintains loaded scene list on game thread for fast substring matching.
 * - Boot Readiness Guard: Defers heavy DXGI swapchain interception until past Splash/Title scenes.
 */

#include "state/state_core.hpp"
#include "core/config/main.hpp"
#include "core/hook_engine.hpp"
#include "core/util/log.hpp"
#include "il2cpp/registry.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace State {

namespace {

// ==================== Constants & Types ====================
constexpr bool kLog = true;
constexpr int kGfxDeviceDirect3D11 = 2;
constexpr int kGfxDeviceDirect3D12 = 18;
constexpr int kGfxDeviceVulkan = 21;

using GraphicsDeviceTypeFn = int32_t (*)(const MethodInfo* method);

// ==================== IL2CPP Metadata Reflection ====================
il2cpp::AutoClass _clsSystemInfo{"SystemInfo", "UnityEngine", "UnityEngine.CoreModule"};
il2cpp::AutoMethod<GraphicsDeviceTypeFn> _fnGraphicsDeviceType{&_clsSystemInfo, "get_graphicsDeviceType", 0};

// ==================== Internal State ====================
bool gameReady = false;
Orient orient = O_UNKNOWN;
float physAspect = 1.7778f;
std::atomic<int> graphicsDeviceType{-1};

// Game-thread only (scene hooks + F12), no locking needed
std::vector<std::wstring> loadedScenes;

// Registered during CRT static init so window resizes are tracked before FreezeEvents.
const bool regResizeSink = [] {
    HookEngine::SetResizeSink(OnClientResized);
    return true;
}();

const wchar_t* DeviceNameFor(int type) {
    switch (type) {
    case kGfxDeviceDirect3D11:
        return L"Direct3D11";
    case kGfxDeviceDirect3D12:
        return L"Direct3D12";
    case kGfxDeviceVulkan:
        return L"Vulkan";
    default:
        return L"Other";
    }
}

} // namespace

// ==================== Public API ====================

// -------------------- State Queries --------------------

float GetPhysAspect() {
    return physAspect;
}
Orient GetOrient() {
    return orient;
}
bool IsGameReady() {
    return gameReady;
}

int GetGraphicsDeviceType() {
    if (!Config::enabled || !Config::D3d12ComputeCompat) return kGfxDeviceDirect3D11;
    const int cached = graphicsDeviceType.load(std::memory_order_acquire);
    if (cached >= 0) return cached;
    if (!_fnGraphicsDeviceType) return -1;
    const int type = _fnGraphicsDeviceType(nullptr);
    graphicsDeviceType.store(type, std::memory_order_release);
    log_write<kLog>(L"[state] Graphics device type: {} ({})\n", type, DeviceNameFor(type));
    return type;
}

bool IsD3D11() {
    if (!Config::enabled || !Config::D3d12ComputeCompat) return true;
    return GetGraphicsDeviceType() == kGfxDeviceDirect3D11;
}

const wchar_t* GetGraphicsDeviceName() {
    return DeviceNameFor(GetGraphicsDeviceType());
}

// -------------------- Scene Tracking --------------------

void AddLoadedScene(std::wstring_view name) {
    if (name.empty()) return;
    if (std::ranges::find(loadedScenes, name) == loadedScenes.end()) loadedScenes.emplace_back(name);
}

void RemoveLoadedScene(std::wstring_view name) {
    if (name.empty()) return;
    std::erase(loadedScenes, name);
}

bool HasScene(std::wstring_view name) {
    return std::ranges::any_of(loadedScenes, [&](const auto& scene) { return scene.contains(name); });
}

// -------------------- Aspect & Geometry Management --------------------

void OnClientResized(int width, int height) {
    if (width <= 0 || height <= 0) return;
    const float newPhysAspect = static_cast<float>(width) / static_cast<float>(height);

    Orient newOrient = (newPhysAspect > 1.0f) ? O_LANDSCAPE : O_PORTRAIT;
    if (newOrient == orient) {
        physAspect = newPhysAspect;
    } else {
        Orient oldOrient = orient;
        orient = newOrient;
        physAspect = newPhysAspect;
        log_write<kLog>(
            L"[state] Orient {} -> {} (aspect={:.4f})\n", static_cast<int>(oldOrient), static_cast<int>(newOrient),
            newPhysAspect
        );
        OrientChanged.publish(oldOrient, newOrient);
    }
}

// -------------------- Boot Lifecycle Guard --------------------

void TryMarkGameReady(std::wstring_view sceneName) {
    if (gameReady) return;
    if (sceneName.empty()) return;
    if (sceneName == L"Splash" || sceneName == L"Title") return;
    gameReady = true;
    log_write<kLog>(L"[state] DXGI guard activated on '{}'\n", sceneName);
}

} // namespace State
