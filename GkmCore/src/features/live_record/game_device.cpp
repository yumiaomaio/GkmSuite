/**
 * @file game_device.cpp
 * @brief Captures the DXGI adapter LUID used by the game's primary D3D11 device.
 *
 * Key Mechanisms:
 * - DllMain Device Interception: Hooks D3D11CreateDevice and D3D11CreateDeviceAndSwapChain
 *   before Unity creates its main device, using a first-capture-wins adapter LUID policy.
 * - Thread Reentrancy Guard: Skips devices created inside InternalDeviceCreationScope so
 *   off-thread recorder encoder probes do not overwrite or race the game's adapter record.
 */

#include "features/live_record/game_device.hpp"

#include "core/hook_registry.hpp"
#include "core/util/log.hpp"

#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>

#include <cstring>
#include <mutex>

namespace LiveRecord {
namespace {

// ==================== Constants & Types ====================
constexpr bool kLog = true;

// ==================== Internal State ====================

thread_local int internalDeviceCreationDepth = 0;
std::mutex adapterMutex;
char adapterLuid[8] = {};
bool adapterValid = false;

// ==================== Hook Declarations & Orig ====================

void* D3D11Export(const char* name);
void* ResolveD3D11CreateDevice();
void* ResolveD3D11CreateDeviceAndSwapChain();

HRESULT WINAPI D3D11CreateDevice_Hook(
    IDXGIAdapter* adapter, D3D_DRIVER_TYPE driverType, HMODULE software, UINT flags,
    const D3D_FEATURE_LEVEL* featureLevels, UINT featureLevelCount, UINT sdkVersion, ID3D11Device** device,
    D3D_FEATURE_LEVEL* featureLevel, ID3D11DeviceContext** context
);
decltype(&D3D11CreateDevice_Hook) D3D11CreateDevice_Orig = nullptr;

HRESULT WINAPI D3D11CreateDeviceAndSwapChain_Hook(
    IDXGIAdapter* adapter, D3D_DRIVER_TYPE driverType, HMODULE software, UINT flags,
    const D3D_FEATURE_LEVEL* featureLevels, UINT featureLevelCount, UINT sdkVersion,
    const DXGI_SWAP_CHAIN_DESC* swapChainDesc, IDXGISwapChain** swapChain, ID3D11Device** device,
    D3D_FEATURE_LEVEL* featureLevel, ID3D11DeviceContext** context
);
decltype(&D3D11CreateDeviceAndSwapChain_Hook) D3D11CreateDeviceAndSwapChain_Orig = nullptr;

// ==================== Auto Registration ====================

AutoHookNative _regCreateDevice{
    "D3D11CreateDevice", NativeHookPhase::DllMain, &ResolveD3D11CreateDevice, D3D11CreateDevice_Hook,
    &D3D11CreateDevice_Orig
};

AutoHookNative _regCreateDeviceAndSwapChain{
    "D3D11CreateDeviceAndSwapChain", NativeHookPhase::DllMain, &ResolveD3D11CreateDeviceAndSwapChain,
    D3D11CreateDeviceAndSwapChain_Hook, &D3D11CreateDeviceAndSwapChain_Orig
};

// ==================== Implementation & Slices ====================

// -------------------- Adapter Capture --------------------

void* D3D11Export(const char* name) {
    const HMODULE d3d11 = GetModuleHandleW(L"d3d11.dll");
    return d3d11 ? reinterpret_cast<void*>(GetProcAddress(d3d11, name)) : nullptr;
}

void* ResolveD3D11CreateDevice() {
    return D3D11Export("D3D11CreateDevice");
}

void* ResolveD3D11CreateDeviceAndSwapChain() {
    return D3D11Export("D3D11CreateDeviceAndSwapChain");
}

bool SetGameAdapterLuid(const char luid[8]) {
    if (!luid) return false;
    const std::scoped_lock lock(adapterMutex);
    if (adapterValid) return false;
    std::memcpy(adapterLuid, luid, 8);
    adapterValid = true;
    return true;
}

void CaptureAdapter(ID3D11Device* device) {
    if (!device || internalDeviceCreationDepth > 0) return;

    IDXGIDevice* dxgiDevice = nullptr;
    if (FAILED(device->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxgiDevice)))) {
        return;
    }
    IDXGIAdapter* adapter = nullptr;
    DXGI_ADAPTER_DESC desc{};
    const bool resolved = SUCCEEDED(dxgiDevice->GetAdapter(&adapter)) && SUCCEEDED(adapter->GetDesc(&desc));
    if (adapter) adapter->Release();
    dxgiDevice->Release();
    if (!resolved) return;

    char luid[8] = {};
    std::memcpy(luid, &desc.AdapterLuid, 8);
    if (!SetGameAdapterLuid(luid)) return;

    log_write<kLog>(
        L"[game] adapter captured: '{}' luid={:08X}{:08X}\n", desc.Description,
        static_cast<unsigned long>(desc.AdapterLuid.HighPart), static_cast<unsigned long>(desc.AdapterLuid.LowPart)
    );
}

// d3d11.dll!D3D11CreateDevice
HRESULT WINAPI D3D11CreateDevice_Hook(
    IDXGIAdapter* adapter, D3D_DRIVER_TYPE driverType, HMODULE software, UINT flags,
    const D3D_FEATURE_LEVEL* featureLevels, UINT featureLevelCount, UINT sdkVersion, ID3D11Device** device,
    D3D_FEATURE_LEVEL* featureLevel, ID3D11DeviceContext** context
) {
    const HRESULT hr = D3D11CreateDevice_Orig(
        adapter, driverType, software, flags, featureLevels, featureLevelCount, sdkVersion, device, featureLevel,
        context
    );
    if (SUCCEEDED(hr) && device) CaptureAdapter(*device);
    return hr;
}

// d3d11.dll!D3D11CreateDeviceAndSwapChain
HRESULT WINAPI D3D11CreateDeviceAndSwapChain_Hook(
    IDXGIAdapter* adapter, D3D_DRIVER_TYPE driverType, HMODULE software, UINT flags,
    const D3D_FEATURE_LEVEL* featureLevels, UINT featureLevelCount, UINT sdkVersion,
    const DXGI_SWAP_CHAIN_DESC* swapChainDesc, IDXGISwapChain** swapChain, ID3D11Device** device,
    D3D_FEATURE_LEVEL* featureLevel, ID3D11DeviceContext** context
) {
    const HRESULT hr = D3D11CreateDeviceAndSwapChain_Orig(
        adapter, driverType, software, flags, featureLevels, featureLevelCount, sdkVersion, swapChainDesc, swapChain,
        device, featureLevel, context
    );
    if (SUCCEEDED(hr) && device) CaptureAdapter(*device);
    return hr;
}

} // namespace

// ==================== Public API ====================

InternalDeviceCreationScope::InternalDeviceCreationScope() {
    ++internalDeviceCreationDepth;
}
InternalDeviceCreationScope::~InternalDeviceCreationScope() {
    --internalDeviceCreationDepth;
}

const char* GetGameAdapterLuid() {
    const std::scoped_lock lock(adapterMutex);
    return adapterValid ? adapterLuid : nullptr;
}

} // namespace LiveRecord
