/**
 * @file convert.cpp
 * @brief Pure GPU D3D11 shader conversion for NV12, P010, and planar 4:4:4 targets.
 *
 * Key Mechanisms:
 * - Dispatches CSHdr10 for owned HDR 4:2:0 UAV targets, keeping PS passes for external RTV surfaces.
 * - Caches ConvertParams constant buffer contents across frames to skip redundant GPU uploads.
 * - Holds MultithreadEnterGuard and PipelineStateScope outside POD-only SEH draw/dispatch leaves.
 */
#include "recorder/engine/gpu/convert.hpp"
#include "recorder/engine/gpu/d3d11_resources.hpp"
#include "recorder/engine/gpu/d3d11_state.hpp"

#include "../../common/util/log.hpp"

#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace {

// ==================== Constants & Types ====================

constexpr bool kLog = true;
namespace Detail = record::gpu::detail;
using Microsoft::WRL::ComPtr;

struct ConverterState {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11VertexShader> vertexShader;
    ComPtr<ID3D11VertexShader> vertexShaderFlip;
    ComPtr<ID3D11PixelShader> pixelShaderY;
    ComPtr<ID3D11PixelShader> pixelShaderUV;
    ComPtr<ID3D11PixelShader> pixelShaderY10;
    ComPtr<ID3D11PixelShader> pixelShaderUV10;
    ComPtr<ID3D11PixelShader> pixelShaderMrt;
    ComPtr<ID3D11PixelShader> pixelShaderMrt10;
    ComPtr<ID3D11PixelShader> pixelShaderYHdr10;
    ComPtr<ID3D11PixelShader> pixelShaderUVHdr10;
    ComPtr<ID3D11PixelShader> pixelShaderMrtHdr10;
    ComPtr<ID3D11ComputeShader> computeShaderHdr10;
    ComPtr<ID3D11Buffer> constants;
    ComPtr<ID3D11SamplerState> sampler;
    ComPtr<ID3D11RasterizerState> rasterizer;
    ComPtr<ID3D11Texture2D> planes444[3];
    ComPtr<ID3D11RenderTargetView> planeViews444[3];

    int planes444Depth = 0;
    UINT planes444Width = 0;
    UINT planes444Height = 0;

    Detail::SourceViewCache sourceCache;
    ID3D11ShaderResourceView* activeSourceView = nullptr;

    UINT width = 0;
    UINT height = 0;
    bool shadersReady = false;
    bool hasConstants = false;
    float lastConstants[8] = {};
};

// POD-only descriptors so SEH leaf helpers contain zero C++ objects requiring unwinding.
struct SemiPlanarPassParams {
    ID3D11DeviceContext* context = nullptr;
    ID3D11Buffer* constantBuffer = nullptr;
    ID3D11VertexShader* vertexShader = nullptr;
    ID3D11PixelShader* yShader = nullptr;
    ID3D11PixelShader* uvShader = nullptr;
    ID3D11RasterizerState* rasterizer = nullptr;
    ID3D11ShaderResourceView* sourceView = nullptr;
    ID3D11SamplerState* sampler = nullptr;
    ID3D11RenderTargetView* yPlaneView = nullptr;
    ID3D11RenderTargetView* uvPlaneView = nullptr;
    UINT width = 0;
    UINT height = 0;
    bool updateConstants = true;
    float constants[8] = {};
};

struct ComputeHdr10PassParams {
    ID3D11DeviceContext* context = nullptr;
    ID3D11Buffer* constantBuffer = nullptr;
    ID3D11ComputeShader* computeShader = nullptr;
    ID3D11ShaderResourceView* sourceView = nullptr;
    ID3D11UnorderedAccessView* uavs[2] = {};
    UINT groupsX = 0;
    UINT groupsY = 0;
    bool updateConstants = true;
    float constants[8] = {};
};

struct MrtPassParams {
    ID3D11DeviceContext* context = nullptr;
    ID3D11Buffer* constantBuffer = nullptr;
    ID3D11VertexShader* vertexShader = nullptr;
    ID3D11PixelShader* mrtShader = nullptr;
    ID3D11RasterizerState* rasterizer = nullptr;
    ID3D11ShaderResourceView* sourceView = nullptr;
    ID3D11SamplerState* sampler = nullptr;
    ID3D11RenderTargetView* planeViews[3] = {};
    UINT width = 0;
    UINT height = 0;
    bool updateConstants = true;
    bool flushForExternal = false;
    float constants[8] = {};
};

// ==================== Internal State ====================

ConverterState convertState;

// ==================== Implementation & Slices ====================

// -------------------- Device & Shader Setup --------------------

bool AcquireConvertDevice(void* sourceTexture) {
    bool invalidated = false;
    Microsoft::WRL::ComPtr<ID3D11Device> nextDevice = convertState.device;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> nextContext = convertState.context;
    const bool ok = Detail::AcquireDevice(sourceTexture, nextDevice, nextContext, &invalidated);
    if (invalidated) {
        Detail::ReleaseConvertResources();
    }
    if (!ok) return false;
    convertState.device = std::move(nextDevice);
    convertState.context = std::move(nextContext);
    return true;
}

bool EnsureShaders() {
    if (convertState.shadersReady) return true;
    if (!convertState.device) return false;

    auto createVertex = [&](Detail::ShaderId id, Microsoft::WRL::ComPtr<ID3D11VertexShader>& target) {
        DWORD size = 0;
        const void* data = Detail::LoadShaderBlob(id, size);
        return data && SUCCEEDED(convertState.device->CreateVertexShader(data, size, nullptr, &target));
    };
    auto createPixel = [&](Detail::ShaderId id, Microsoft::WRL::ComPtr<ID3D11PixelShader>& target) {
        DWORD size = 0;
        const void* data = Detail::LoadShaderBlob(id, size);
        return data && SUCCEEDED(convertState.device->CreatePixelShader(data, size, nullptr, &target));
    };
    auto createCompute = [&](Detail::ShaderId id, Microsoft::WRL::ComPtr<ID3D11ComputeShader>& target) {
        DWORD size = 0;
        const void* data = Detail::LoadShaderBlob(id, size);
        return data && SUCCEEDED(convertState.device->CreateComputeShader(data, size, nullptr, &target));
    };

    if (!createVertex(Detail::kShaderVertex, convertState.vertexShader)) return false;
    if (!createVertex(Detail::kShaderVertexFlip, convertState.vertexShaderFlip)) return false;
    if (!createPixel(Detail::kShaderPixelY, convertState.pixelShaderY)) return false;
    if (!createPixel(Detail::kShaderPixelUV, convertState.pixelShaderUV)) return false;
    if (!createPixel(Detail::kShaderPixelY10, convertState.pixelShaderY10)) return false;
    if (!createPixel(Detail::kShaderPixelUV10, convertState.pixelShaderUV10)) return false;
    if (!createPixel(Detail::kShaderPixelMrt, convertState.pixelShaderMrt)) return false;
    if (!createPixel(Detail::kShaderPixelMrt10, convertState.pixelShaderMrt10)) return false;
    if (!createPixel(Detail::kShaderPixelYHdr10, convertState.pixelShaderYHdr10)) return false;
    if (!createPixel(Detail::kShaderPixelUVHdr10, convertState.pixelShaderUVHdr10)) return false;
    if (!createPixel(Detail::kShaderPixelMrtHdr10, convertState.pixelShaderMrtHdr10)) return false;
    if (!createCompute(Detail::kShaderCSHdr10, convertState.computeShaderHdr10)) return false;

    D3D11_BUFFER_DESC bufferDesc{};
    bufferDesc.ByteWidth = 32;
    bufferDesc.Usage = D3D11_USAGE_DEFAULT;
    bufferDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    if (FAILED(convertState.device->CreateBuffer(&bufferDesc, nullptr, &convertState.constants))) {
        return false;
    }

    // Fullscreen triangle uses SV_VertexID without UVs; linear sampler averages 2x2 chroma blocks.
    if (!Detail::CreateLinearSampler(convertState.device.Get(), convertState.sampler)) return false;
    if (!Detail::CreateFullscreenRasterizer(convertState.device.Get(), convertState.rasterizer)) {
        return false;
    }

    convertState.shadersReady = true;
    return true;
}

bool EnsureSourceView(void* sourceTexture, bool hdr, bool requireEvenSize) {
    if (!sourceTexture || !convertState.device) return false;
    auto* source = static_cast<ID3D11Texture2D*>(sourceTexture);

    D3D11_TEXTURE2D_DESC sourceDesc{};
    source->GetDesc(&sourceDesc);

    if (!Detail::IsSupportedSourceTextureFormat(sourceDesc.Format, hdr) || sourceDesc.SampleDesc.Count != 1 ||
        sourceDesc.MipLevels != 1 || sourceDesc.ArraySize != 1) {
        log_write<kLog>(
            L"[record] EnsureSourceView unsupported: fmt={} hdr={} samples={} mips={} array={}\n",
            static_cast<int>(sourceDesc.Format), hdr ? 1 : 0, sourceDesc.SampleDesc.Count, sourceDesc.MipLevels,
            sourceDesc.ArraySize
        );
        return false;
    }

    const UINT width = sourceDesc.Width;
    const UINT height = sourceDesc.Height;
    const bool validSize = requireEvenSize ? (width >= 2 && height >= 2 && (width & 1) == 0 && (height & 1) == 0)
                                           : (width >= 1 && height >= 1);
    if (!validSize) {
        log_write<kLog>(L"[record] EnsureSourceView invalid size: {}x{}\n", width, height);
        return false;
    }

    if (!convertState.sourceCache.Acquire(
            convertState.device.Get(), source, sourceDesc, convertState.activeSourceView, /*logFailure=*/true
        )) {
        return false;
    }

    convertState.width = width;
    convertState.height = height;
    return true;
}

// -------------------- Owned Plane Targets --------------------

bool Ensure444TargetPlanes(UINT width, UINT height, int bitDepth) {
    const bool planesReady = convertState.planes444Width == width && convertState.planes444Height == height &&
        convertState.planes444Depth == bitDepth && convertState.planes444[0] && convertState.planes444[1] &&
        convertState.planes444[2] && convertState.planeViews444[0] && convertState.planeViews444[1] &&
        convertState.planeViews444[2];
    if (planesReady) return true;

    convertState.planes444Width = 0;
    convertState.planes444Height = 0;
    convertState.planes444Depth = 0;
    for (int i = 0; i < 3; ++i) {
        convertState.planes444[i].Reset();
        convertState.planeViews444[i].Reset();
    }

    const DXGI_FORMAT format = bitDepth == 10 ? DXGI_FORMAT_R16_UNORM : DXGI_FORMAT_R8_UNORM;
    for (int i = 0; i < 3; ++i) {
        if (!Detail::CreateGpuTargetPlane(
                convertState.device.Get(), format, width, height, false, convertState.planes444[i],
                convertState.planeViews444[i]
            )) {
            return false;
        }
    }
    convertState.planes444Width = width;
    convertState.planes444Height = height;
    convertState.planes444Depth = bitDepth;
    return true;
}

// -------------------- Constant Buffer & Pass Helpers --------------------

float LinearNitsToPq(float nits) {
    const double y = std::clamp(static_cast<double>(nits) / 10000.0, 0.0, 1.0);
    if (y <= 0.0) return 0.0f;
    constexpr double kM1 = 2610.0 / 16384.0;
    constexpr double kM2 = (2523.0 / 4096.0) * 128.0;
    constexpr double kC1 = 3424.0 / 4096.0;
    constexpr double kC2 = (2413.0 / 4096.0) * 32.0;
    constexpr double kC3 = (2392.0 / 4096.0) * 32.0;
    const double yp = std::pow(y, kM1);
    const double ratio = (kC1 + kC2 * yp) / (1.0 + kC3 * yp);
    return ratio > 0.0 ? static_cast<float>(std::pow(ratio, kM2)) : 0.0f;
}

void FillConvertConstants(const record::gpu::ConvertOptions& options, bool flipY, float outData[8]) {
    const float paperWhite = options.hdrPaperWhiteNits > 0.0f ? options.hdrPaperWhiteNits : 203.0f;
    const float maxNits = options.hdrMaxNits > 0.0f ? options.hdrMaxNits : 4000.0f;
    const float maxT = LinearNitsToPq(maxNits);
    const float ks = std::max(1.5f * maxT - 0.5f, 0.0f);
    outData[0] = paperWhite;
    outData[1] = maxNits;
    outData[2] = options.limitedRange ? 1.0f : 0.0f;
    outData[3] = options.hdrRollOff ? 1.0f : 0.0f;
    outData[4] = maxT;
    outData[5] = ks;
    outData[6] = flipY ? 1.0f : 0.0f;
    outData[7] = 0.0f;
}

bool NeedsConstantsUpdate(const float constants[8]) {
    if (convertState.hasConstants &&
        std::equal(convertState.lastConstants, convertState.lastConstants + 8, constants)) {
        return false;
    }
    std::copy(constants, constants + 8, convertState.lastConstants);
    convertState.hasConstants = true;
    return true;
}

bool RenderPlanesRaw(const SemiPlanarPassParams& params) {
    if (params.updateConstants) {
        params.context->UpdateSubresource(params.constantBuffer, 0, nullptr, params.constants, 0, 0);
    }
    Detail::BindAndDrawFullscreen(
        params.context, params.yPlaneView, params.width, params.height, params.vertexShader, params.yShader,
        params.rasterizer, params.sourceView, params.sampler, params.constantBuffer
    );
    Detail::BindAndDrawFullscreen(
        params.context, params.uvPlaneView, params.width / 2, params.height / 2, params.vertexShader, params.uvShader,
        params.rasterizer, params.sourceView, params.sampler, params.constantBuffer
    );
    return true;
}

bool RenderPlanesWithSeh(const SemiPlanarPassParams& params) {
    __try {
        return RenderPlanesRaw(params);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool RenderComputeHdr10Raw(const ComputeHdr10PassParams& params) {
    if (params.updateConstants) {
        params.context->UpdateSubresource(params.constantBuffer, 0, nullptr, params.constants, 0, 0);
    }
    Detail::BindAndDispatchCompute(
        params.context, params.uavs, params.computeShader, params.sourceView, params.constantBuffer, params.groupsX,
        params.groupsY
    );
    return true;
}

bool RenderComputeHdr10WithSeh(const ComputeHdr10PassParams& params) {
    __try {
        return RenderComputeHdr10Raw(params);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool Render444PlanesRaw(const MrtPassParams& params) {
    if (params.updateConstants) {
        params.context->UpdateSubresource(params.constantBuffer, 0, nullptr, params.constants, 0, 0);
    }
    Detail::BindAndDrawFullscreenMrt(
        params.context, params.planeViews, params.width, params.height, params.vertexShader, params.mrtShader,
        params.rasterizer, params.sourceView, params.sampler, params.constantBuffer
    );
    if (params.flushForExternal) {
        // CUDA interop reads through a separate driver queue; flush the D3D11 writes out.
        params.context->Flush();
    }
    return true;
}

bool Render444PlanesWithSeh(const MrtPassParams& params) {
    __try {
        return Render444PlanesRaw(params);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

} // namespace

namespace record::gpu {

namespace detail {

bool ConvertSemiPlanarToOwnedTargets(
    void* sourceTexture, int bitDepth, ID3D11RenderTargetView* yRtv, ID3D11RenderTargetView* uvRtv,
    ID3D11UnorderedAccessView* yUav, ID3D11UnorderedAccessView* uvUav, int width, int height, bool flipY,
    const ConvertOptions& options
) {
    if (!sourceTexture || width <= 0 || height <= 0) return false;
    if (bitDepth != 8 && bitDepth != 10) return false;
    if (options.hdr && bitDepth != 10) return false;
    const bool useCompute = options.hdr && yUav && uvUav;
    if (!useCompute && (!yRtv || !uvRtv)) return false;

    if (!AcquireConvertDevice(sourceTexture)) return false;
    MultithreadEnterGuard mtGuard(convertState.context.Get());
    if (!EnsureSourceView(sourceTexture, options.hdr, /*requireEvenSize=*/true)) return false;
    if (static_cast<int>(convertState.width) != width || static_cast<int>(convertState.height) != height) {
        return false;
    }
    if (!EnsureShaders()) return false;

    if (useCompute) {
        ComputeHdr10PassParams params{
            .context = convertState.context.Get(),
            .constantBuffer = convertState.constants.Get(),
            .computeShader = convertState.computeShaderHdr10.Get(),
            .sourceView = convertState.activeSourceView,
            .uavs = {yUav, uvUav},
            .groupsX = static_cast<UINT>((width / 2 + 7) / 8),
            .groupsY = static_cast<UINT>((height / 2 + 7) / 8),
        };
        FillConvertConstants(options, flipY, params.constants);
        params.updateConstants = NeedsConstantsUpdate(params.constants);

        bool ok = false;
        {
            PipelineStateScope stateGuard(convertState.context.Get());
            ok = RenderComputeHdr10WithSeh(params);
        }
        if (!ok) {
            convertState.hasConstants = false;
            log_write<kLog>(L"[record] hdr10 compute conversion raised an exception\n");
        }
        return ok;
    }

    ID3D11PixelShader* const yShader = options.hdr
        ? convertState.pixelShaderYHdr10.Get()
        : (bitDepth == 10 ? convertState.pixelShaderY10.Get() : convertState.pixelShaderY.Get());
    ID3D11PixelShader* const uvShader = options.hdr
        ? convertState.pixelShaderUVHdr10.Get()
        : (bitDepth == 10 ? convertState.pixelShaderUV10.Get() : convertState.pixelShaderUV.Get());

    SemiPlanarPassParams params{
        .context = convertState.context.Get(),
        .constantBuffer = convertState.constants.Get(),
        .vertexShader = flipY ? convertState.vertexShaderFlip.Get() : convertState.vertexShader.Get(),
        .yShader = yShader,
        .uvShader = uvShader,
        .rasterizer = convertState.rasterizer.Get(),
        .sourceView = convertState.activeSourceView,
        .sampler = convertState.sampler.Get(),
        .yPlaneView = yRtv,
        .uvPlaneView = uvRtv,
        .width = static_cast<UINT>(width),
        .height = static_cast<UINT>(height),
    };
    FillConvertConstants(options, /*flipY=*/false, params.constants);
    params.updateConstants = NeedsConstantsUpdate(params.constants);

    bool ok = false;
    {
        PipelineStateScope stateGuard(convertState.context.Get());
        ok = RenderPlanesWithSeh(params);
    }
    if (!ok) {
        convertState.hasConstants = false;
        log_write<kLog>(L"[record] nv12: plane conversion raised an exception\n");
    }
    return ok;
}

bool Convert444ToOwnedTargets(
    void* sourceTexture, int bitDepth, ID3D11RenderTargetView* const planeViews[3], int width, int height, bool flipY,
    const ConvertOptions& options, bool flushForExternal
) {
    if (!sourceTexture || !planeViews || !planeViews[0] || !planeViews[1] || !planeViews[2] || width <= 0 ||
        height <= 0) {
        return false;
    }
    if (bitDepth != 8 && bitDepth != 10) return false;
    if (options.hdr && bitDepth != 10) return false;
    if (!AcquireConvertDevice(sourceTexture)) return false;
    MultithreadEnterGuard mtGuard(convertState.context.Get());
    if (!EnsureSourceView(sourceTexture, options.hdr, /*requireEvenSize=*/false)) return false;
    if (static_cast<int>(convertState.width) != width || static_cast<int>(convertState.height) != height) {
        return false;
    }
    if (!EnsureShaders()) return false;

    ID3D11PixelShader* const mrtShader = options.hdr
        ? convertState.pixelShaderMrtHdr10.Get()
        : (bitDepth == 10 ? convertState.pixelShaderMrt10.Get() : convertState.pixelShaderMrt.Get());
    if (!mrtShader) return false;

    MrtPassParams params{
        .context = convertState.context.Get(),
        .constantBuffer = convertState.constants.Get(),
        .vertexShader = flipY ? convertState.vertexShaderFlip.Get() : convertState.vertexShader.Get(),
        .mrtShader = mrtShader,
        .rasterizer = convertState.rasterizer.Get(),
        .sourceView = convertState.activeSourceView,
        .sampler = convertState.sampler.Get(),
        .planeViews = {planeViews[0], planeViews[1], planeViews[2]},
        .width = static_cast<UINT>(width),
        .height = static_cast<UINT>(height),
        .flushForExternal = flushForExternal,
    };
    FillConvertConstants(options, /*flipY=*/false, params.constants);
    params.updateConstants = NeedsConstantsUpdate(params.constants);

    bool ok;
    {
        PipelineStateScope stateGuard(convertState.context.Get());
        ok = Render444PlanesWithSeh(params);
    }
    if (!ok) {
        convertState.hasConstants = false;
        log_write<kLog>(L"[record] 444: plane conversion raised an exception\n");
    }
    return ok;
}

void ReleaseConvertResources() {
    convertState = {};
}

} // namespace detail

// ==================== Public API ====================

bool ConvertToPlanes(
    void* sourceTexture, int bitDepth, void* yPlaneView, void* uvPlaneView, int width, int height, bool flipY,
    const ConvertOptions& options
) {
    return detail::ConvertSemiPlanarToOwnedTargets(
        sourceTexture, bitDepth, static_cast<ID3D11RenderTargetView*>(yPlaneView),
        static_cast<ID3D11RenderTargetView*>(uvPlaneView), nullptr, nullptr, width, height, flipY, options
    );
}

bool Prepare444Planes(void* sourceTexture, int width, int height, int bitDepth, Plane444Targets& targets) {
    if (!sourceTexture || width <= 0 || height <= 0) return false;
    if (bitDepth != 8 && bitDepth != 10) return false;
    if (!AcquireConvertDevice(sourceTexture)) return false;
    Detail::MultithreadEnterGuard mtGuard(convertState.context.Get());
    if (!EnsureShaders()) return false;
    if (!Ensure444TargetPlanes(static_cast<UINT>(width), static_cast<UINT>(height), bitDepth)) {
        return false;
    }

    targets.yView = convertState.planeViews444[0].Get();
    targets.uView = convertState.planeViews444[1].Get();
    targets.vView = convertState.planeViews444[2].Get();
    targets.yTexture = convertState.planes444[0].Get();
    targets.uTexture = convertState.planes444[1].Get();
    targets.vTexture = convertState.planes444[2].Get();
    return true;
}

bool ConvertTo444Planes(
    void* sourceTexture, int bitDepth, int width, int height, bool flipY, const ConvertOptions& options
) {
    if (convertState.planes444Width != static_cast<UINT>(width) ||
        convertState.planes444Height != static_cast<UINT>(height) || convertState.planes444Depth != bitDepth) {
        return false;
    }
    ID3D11RenderTargetView* const views[3] = {
        convertState.planeViews444[0].Get(),
        convertState.planeViews444[1].Get(),
        convertState.planeViews444[2].Get(),
    };
    return detail::Convert444ToOwnedTargets(
        sourceTexture, bitDepth, views, width, height, flipY, options, /*flushForExternal=*/true
    );
}

} // namespace record::gpu
