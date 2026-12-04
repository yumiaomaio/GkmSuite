/**
 * @file cuda_bridge.cpp
 * @brief Dynamic CUDA driver loader, LUID-matched device initialization, and D3D11 interop copier.
 *
 * Key Mechanisms:
 * - Enumerates CUDA ordinals via cuDeviceGetCount to match the D3D11 adapter LUID on hybrid GPUs.
 * - Registers D3D11 planes and batches map/2D-async-copy/unmap across all three planes on FFmpeg's stream.
 * - Uses an internal RAII context push/pop guard checking CUresult and validates frame plane strides.
 */
#include "recorder/engine/encode/ffmpeg/cuda_bridge.hpp"

#include "recorder/common/util/log.hpp"

#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <wrl/client.h>

extern "C" {
#include <libavutil/hwcontext.h>
}

#include <atomic>
#include <cstring>
#include <mutex>
#include <string>

// Local mirror of AVCUDADeviceContext (cuda.h is not part of the build).
struct AVCUDADeviceContext {
    void* cuda_ctx;
    void* stream;
    void* internal;
};

namespace {

// ==================== Constants & Types ====================

constexpr bool kLog = true;

using CUresult = int;
using CUcontext = void*;
using CUstream = void*;
using CUarray = void*;
using CUdeviceptr = unsigned long long;
struct CUgraphicsResource_st;
using CUgraphicsResource = CUgraphicsResource_st*;

struct CUDA_MEMCPY2D {
    size_t srcXInBytes, srcY;
    int srcMemoryType;
    const void* srcHost;
    CUdeviceptr srcDevice;
    CUarray srcArray;
    size_t srcPitch;
    size_t dstXInBytes, dstY;
    int dstMemoryType;
    void* dstHost;
    CUdeviceptr dstDevice;
    CUarray dstArray;
    size_t dstPitch;
    size_t WidthInBytes, Height;
};

constexpr int CU_MEMORYTYPE_DEVICE = 2;
constexpr int CU_MEMORYTYPE_ARRAY = 3;
constexpr unsigned CU_GRAPHICS_REGISTER_FLAGS_NONE = 0u;
constexpr int CUDA_SUCCESS = 0;

// ==================== Internal State ====================

CUresult (*cuInitDriver)(unsigned) = nullptr;
CUresult (*cuDeviceGetCount)(int*) = nullptr;
CUresult (*cuDeviceGet)(int*, int) = nullptr;
CUresult (*cuDeviceGetLuid)(char*, unsigned*, int) = nullptr;
CUresult (*cuCtxPushCurrent)(CUcontext) = nullptr;
CUresult (*cuCtxPopCurrent)(CUcontext*) = nullptr;
CUresult (*cuMemcpy2D)(const CUDA_MEMCPY2D*) = nullptr;
CUresult (*cuMemcpy2DAsync)(const CUDA_MEMCPY2D*, CUstream) = nullptr;
CUresult (*cuGraphicsD3D11RegisterResource)(CUgraphicsResource*, ID3D11Texture2D*, unsigned) = nullptr;
CUresult (*cuGraphicsMapResources)(unsigned, CUgraphicsResource*, CUstream) = nullptr;
CUresult (*cuGraphicsUnmapResources)(unsigned, CUgraphicsResource*, CUstream) = nullptr;
CUresult (*cuGraphicsSubResourceGetMappedArray)(CUarray*, CUgraphicsResource, unsigned, unsigned) = nullptr;
CUresult (*cuGraphicsUnregisterResource)(CUgraphicsResource) = nullptr;

std::mutex cudaInitMutex;
std::atomic<AVBufferRef*> deviceRef{nullptr};
std::atomic<CUcontext> cudaContext{nullptr};
std::atomic<CUstream> cudaStream{nullptr};
char initializedLuid[8] = {};
bool hasInitializedLuid = false;
HMODULE driverModule = nullptr;
thread_local int ownedPushDepth = 0;

// ==================== Implementation & Slices ====================

// -------------------- Driver Loading & LUID Match --------------------

void LoadDriverOnce() {
    driverModule = LoadLibraryExA("nvcuda.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!driverModule) return;

    cuInitDriver = reinterpret_cast<CUresult (*)(unsigned)>(GetProcAddress(driverModule, "cuInit"));
    cuDeviceGetCount = reinterpret_cast<CUresult (*)(int*)>(GetProcAddress(driverModule, "cuDeviceGetCount"));
    cuDeviceGet = reinterpret_cast<CUresult (*)(int*, int)>(GetProcAddress(driverModule, "cuDeviceGet"));
    cuDeviceGetLuid =
        reinterpret_cast<CUresult (*)(char*, unsigned*, int)>(GetProcAddress(driverModule, "cuDeviceGetLuid"));
    cuCtxPushCurrent = reinterpret_cast<CUresult (*)(CUcontext)>(GetProcAddress(driverModule, "cuCtxPushCurrent_v2"));
    cuCtxPopCurrent = reinterpret_cast<CUresult (*)(CUcontext*)>(GetProcAddress(driverModule, "cuCtxPopCurrent_v2"));
    cuMemcpy2D = reinterpret_cast<CUresult (*)(const CUDA_MEMCPY2D*)>(GetProcAddress(driverModule, "cuMemcpy2D_v2"));
    cuMemcpy2DAsync = reinterpret_cast<CUresult (*)(const CUDA_MEMCPY2D*, CUstream)>(
        GetProcAddress(driverModule, "cuMemcpy2DAsync_v2")
    );
    cuGraphicsD3D11RegisterResource = reinterpret_cast<CUresult (*)(CUgraphicsResource*, ID3D11Texture2D*, unsigned)>(
        GetProcAddress(driverModule, "cuGraphicsD3D11RegisterResource")
    );
    cuGraphicsMapResources = reinterpret_cast<CUresult (*)(unsigned, CUgraphicsResource*, CUstream)>(
        GetProcAddress(driverModule, "cuGraphicsMapResources")
    );
    cuGraphicsUnmapResources = reinterpret_cast<CUresult (*)(unsigned, CUgraphicsResource*, CUstream)>(
        GetProcAddress(driverModule, "cuGraphicsUnmapResources")
    );
    cuGraphicsSubResourceGetMappedArray =
        reinterpret_cast<CUresult (*)(CUarray*, CUgraphicsResource, unsigned, unsigned)>(
            GetProcAddress(driverModule, "cuGraphicsSubResourceGetMappedArray")
        );
    cuGraphicsUnregisterResource = reinterpret_cast<CUresult (*)(CUgraphicsResource)>(
        GetProcAddress(driverModule, "cuGraphicsUnregisterResource")
    );
}

bool LoadDriver() {
    static std::once_flag once;
    std::call_once(once, LoadDriverOnce);
    return cuInitDriver && cuDeviceGetCount && cuDeviceGet && cuDeviceGetLuid && cuCtxPushCurrent && cuCtxPopCurrent &&
        cuMemcpy2D && cuGraphicsD3D11RegisterResource && cuGraphicsMapResources && cuGraphicsUnmapResources &&
        cuGraphicsSubResourceGetMappedArray && cuGraphicsUnregisterResource;
}

// Adapter LUID of a D3D11 device, used to check that CUDA and D3D11 sit on the same GPU.
bool DeviceLuid(ID3D11Device* device, char out[8]) {
    if (!device) return false;
    Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDevice;
    if (FAILED(device->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(dxgiDevice.GetAddressOf())))) {
        return false;
    }
    Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
    if (FAILED(dxgiDevice->GetAdapter(adapter.GetAddressOf())) || !adapter) return false;
    DXGI_ADAPTER_DESC desc{};
    if (FAILED(adapter->GetDesc(&desc))) return false;
    std::memcpy(out, &desc.AdapterLuid, 8);
    return true;
}

class ScopedCudaContext {
public:
    ScopedCudaContext() {
        CUcontext ctx = cudaContext.load(std::memory_order_acquire);
        if (!ctx || !cuCtxPushCurrent) return;
        const CUresult result = cuCtxPushCurrent(ctx);
        if (result == CUDA_SUCCESS) {
            pushed_ = true;
        } else {
            log_write<kLog>(L"[record] cuda: cuCtxPushCurrent failed ({})\n", result);
        }
    }

    ~ScopedCudaContext() {
        if (!pushed_ || !cuCtxPopCurrent) return;
        CUcontext released = nullptr;
        const CUresult result = cuCtxPopCurrent(&released);
        if (result != CUDA_SUCCESS) {
            log_write<kLog>(L"[record] cuda: cuCtxPopCurrent failed ({})\n", result);
        }
    }

    ScopedCudaContext(const ScopedCudaContext&) = delete;
    ScopedCudaContext& operator=(const ScopedCudaContext&) = delete;
    ScopedCudaContext(ScopedCudaContext&&) = delete;
    ScopedCudaContext& operator=(ScopedCudaContext&&) = delete;

    [[nodiscard]] bool ok() const { return pushed_; }

private:
    bool pushed_ = false;
};

} // namespace

namespace record::cuda {

// ==================== Public API ====================

bool InitializeFor(void* d3d11Device) {
    if (!d3d11Device) return false;

    char d3dLuid[8] = {};
    if (!DeviceLuid(static_cast<ID3D11Device*>(d3d11Device), d3dLuid)) return false;

    // Session start (game thread) and probe worker share one context.
    std::scoped_lock lock(cudaInitMutex);

    if (deviceRef.load(std::memory_order_acquire) && cudaContext.load(std::memory_order_acquire) &&
        hasInitializedLuid) {
        if (std::memcmp(initializedLuid, d3dLuid, 8) == 0) {
            return true;
        }
        log_write<kLog>(L"[record] cuda: cached CUDA device does not match the D3D11 adapter\n");
        return false;
    }

    if (!LoadDriver()) {
        log_write<kLog>(L"[record] cuda: nvcuda.dll unavailable\n");
        return false;
    }
    if (cuInitDriver(0) != CUDA_SUCCESS) {
        log_write<kLog>(L"[record] cuda: cuInit failed\n");
        return false;
    }

    int deviceCount = 0;
    if (cuDeviceGetCount(&deviceCount) != CUDA_SUCCESS || deviceCount <= 0) {
        log_write<kLog>(L"[record] cuda: no CUDA devices available\n");
        return false;
    }

    int matchedOrdinal = -1;
    for (int i = 0; i < deviceCount; ++i) {
        int cudaDevice = 0;
        if (cuDeviceGet(&cudaDevice, i) != CUDA_SUCCESS) continue;
        char cudaLuid[8] = {};
        unsigned nodeMask = 0;
        if (cuDeviceGetLuid(cudaLuid, &nodeMask, cudaDevice) != CUDA_SUCCESS) continue;
        if (std::memcmp(cudaLuid, d3dLuid, 8) == 0) {
            matchedOrdinal = i;
            break;
        }
    }
    if (matchedOrdinal < 0) {
        log_write<kLog>(L"[record] cuda: no CUDA device matches the D3D11 adapter\n");
        return false;
    }

    const std::string deviceOrdinal = std::to_string(matchedOrdinal);
    AVBufferRef* newDeviceRef = nullptr;
    const int status = av_hwdevice_ctx_create(&newDeviceRef, AV_HWDEVICE_TYPE_CUDA, deviceOrdinal.c_str(), nullptr, 0);
    if (status < 0 || !newDeviceRef) {
        log_write<kLog>(L"[record] cuda: av_hwdevice_ctx_create failed ({})\n", status);
        if (newDeviceRef) av_buffer_unref(&newDeviceRef);
        return false;
    }
    auto* hwDevice = reinterpret_cast<AVHWDeviceContext*>(newDeviceRef->data);
    auto* cudaHw = hwDevice ? static_cast<AVCUDADeviceContext*>(hwDevice->hwctx) : nullptr;
    CUcontext newContext = cudaHw ? cudaHw->cuda_ctx : nullptr;
    CUstream newStream = cudaHw ? cudaHw->stream : nullptr;
    if (!newContext) {
        av_buffer_unref(&newDeviceRef);
        return false;
    }

    std::memcpy(initializedLuid, d3dLuid, 8);
    hasInitializedLuid = true;
    cudaStream.store(newStream, std::memory_order_release);
    deviceRef.store(newDeviceRef, std::memory_order_release);
    cudaContext.store(newContext, std::memory_order_release);
    log_write<kLog>(L"[record] cuda: device {} ready\n", matchedOrdinal);
    return true;
}

bool PreferredAdapterLuid(char out[8]) {
    if (!out || !LoadDriver()) return false;
    if (cuInitDriver(0) != CUDA_SUCCESS) return false;
    int deviceCount = 0;
    if (cuDeviceGetCount(&deviceCount) != CUDA_SUCCESS || deviceCount <= 0) return false;
    int cudaDevice = 0;
    if (cuDeviceGet(&cudaDevice, 0) != CUDA_SUCCESS) return false;
    unsigned nodeMask = 0;
    return cuDeviceGetLuid(out, &nodeMask, cudaDevice) == CUDA_SUCCESS;
}

bool Available() {
    CUcontext ctx = cudaContext.load(std::memory_order_acquire);
    AVBufferRef* ref = deviceRef.load(std::memory_order_acquire);
    auto* hwDevice = ref ? reinterpret_cast<AVHWDeviceContext*>(ref->data) : nullptr;
    return ctx != nullptr && hwDevice != nullptr;
}

AVBufferRef* DeviceRef() {
    if (!cudaContext.load(std::memory_order_acquire)) return nullptr;
    return deviceRef.load(std::memory_order_acquire);
}

void PushContext() {
    CUcontext ctx = cudaContext.load(std::memory_order_acquire);
    if (!ctx || !cuCtxPushCurrent) return;
    const CUresult result = cuCtxPushCurrent(ctx);
    if (result == CUDA_SUCCESS) {
        ++ownedPushDepth;
    } else {
        log_write<kLog>(L"[record] cuda: cuCtxPushCurrent failed ({})\n", result);
    }
}

void PopContext() {
    if (ownedPushDepth <= 0 || !cuCtxPopCurrent) return;
    --ownedPushDepth;
    CUcontext released = nullptr;
    const CUresult result = cuCtxPopCurrent(&released);
    if (result != CUDA_SUCCESS) {
        log_write<kLog>(L"[record] cuda: cuCtxPopCurrent failed ({})\n", result);
    }
}

PlaneCopier*
PlaneCopier::Create(void* yTexture, void* uTexture, void* vTexture, int width, int height, int bytesPerSample) {
    if (!Available() || !yTexture || !uTexture || !vTexture) return nullptr;
    if (width <= 0 || height <= 0 || (bytesPerSample != 1 && bytesPerSample != 2)) return nullptr;

    auto* copier = new PlaneCopier();
    copier->width_ = width;
    copier->height_ = height;
    copier->bytesPerSample_ = bytesPerSample;

    bool ok = true;
    {
        ScopedCudaContext ctxGuard;
        if (!ctxGuard.ok()) {
            ok = false;
        } else {
            void* textures[3] = {yTexture, uTexture, vTexture};
            for (int i = 0; i < 3; ++i) {
                auto* texture = static_cast<ID3D11Texture2D*>(textures[i]);
                CUgraphicsResource resource = nullptr;
                const CUresult regResult =
                    cuGraphicsD3D11RegisterResource(&resource, texture, CU_GRAPHICS_REGISTER_FLAGS_NONE);
                if (regResult != CUDA_SUCCESS) {
                    log_write<kLog>(L"[record] cuda: registering plane {} failed ({})\n", i, regResult);
                    ok = false;
                    break;
                }
                copier->resources_[i] = resource;
            }
        }
    }

    if (!ok) {
        delete copier;
        return nullptr;
    }
    return copier;
}

PlaneCopier::~PlaneCopier() {
    ScopedCudaContext ctxGuard;
    for (auto*& resource : resources_) {
        if (resource) {
            if (ctxGuard.ok()) {
                cuGraphicsUnregisterResource(static_cast<CUgraphicsResource>(resource));
            }
            resource = nullptr;
        }
    }
}

bool PlaneCopier::CopyTo(AVFrame* frame) const {
    if (!frame || !Available()) return false;
    if (frame->width != width_ || frame->height != height_) return false;

    const size_t widthInBytes = static_cast<size_t>(width_) * static_cast<size_t>(bytesPerSample_);
    for (int i = 0; i < 3; ++i) {
        if (!frame->data[i] || frame->linesize[i] < static_cast<int>(widthInBytes)) {
            return false;
        }
    }

    CUgraphicsResource res[3] = {
        static_cast<CUgraphicsResource>(resources_[0]),
        static_cast<CUgraphicsResource>(resources_[1]),
        static_cast<CUgraphicsResource>(resources_[2]),
    };
    if (!res[0] || !res[1] || !res[2]) return false;

    ScopedCudaContext ctxGuard;
    if (!ctxGuard.ok()) return false;

    CUstream stream = cudaStream.load(std::memory_order_acquire);
    const bool useAsync = (stream != nullptr && cuMemcpy2DAsync != nullptr);
    CUstream activeStream = useAsync ? stream : nullptr;
    if (const CUresult mapResult = cuGraphicsMapResources(3, res, activeStream); mapResult != CUDA_SUCCESS) {
        log_write<kLog>(L"[record] cuda: cuGraphicsMapResources failed ({})\n", mapResult);
        return false;
    }

    bool ok = true;
    for (int i = 0; i < 3; ++i) {
        CUarray array = nullptr;
        const CUresult arrayResult = cuGraphicsSubResourceGetMappedArray(&array, res[i], 0, 0);
        if (arrayResult != CUDA_SUCCESS || !array) {
            log_write<kLog>(
                L"[record] cuda: cuGraphicsSubResourceGetMappedArray plane {} failed ({})\n", i, arrayResult
            );
            ok = false;
            break;
        }
        CUDA_MEMCPY2D copy{};
        copy.srcMemoryType = CU_MEMORYTYPE_ARRAY;
        copy.srcArray = array;
        copy.dstMemoryType = CU_MEMORYTYPE_DEVICE;
        copy.dstDevice = reinterpret_cast<CUdeviceptr>(frame->data[i]);
        copy.dstPitch = static_cast<size_t>(frame->linesize[i]);
        copy.WidthInBytes = widthInBytes;
        copy.Height = static_cast<size_t>(height_);
        const CUresult copyResult = useAsync ? cuMemcpy2DAsync(&copy, activeStream) : cuMemcpy2D(&copy);
        if (copyResult != CUDA_SUCCESS) {
            log_write<kLog>(L"[record] cuda: 2D copy plane {} failed ({})\n", i, copyResult);
            ok = false;
            break;
        }
    }
    if (const CUresult unmapResult = cuGraphicsUnmapResources(3, res, activeStream); unmapResult != CUDA_SUCCESS) {
        log_write<kLog>(L"[record] cuda: cuGraphicsUnmapResources failed ({})\n", unmapResult);
    }
    return ok;
}

} // namespace record::cuda
