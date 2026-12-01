/**
 * @file scale.cpp
 * @brief Two-pass separable D3D11 Lanczos-3 GPU image scaler.
 *
 * Key Mechanisms:
 * - Uses hardware _SRGB shader resource views for 8-bit typeless/sRGB inputs, keeping shader sRGB decode for UNORM16.
 * - Keeps the horizontal intermediate target in FP16 for both SDR and HDR so linear-light filtering stays accurate.
 * - Updates ScaleParams via D3D11_USAGE_DYNAMIC (MAP_WRITE_DISCARD) without mid-pipeline Flushes.
 */
#include "recorder/engine/gpu/scale.hpp"
#include "recorder/engine/gpu/d3d11_resources.hpp"
#include "recorder/engine/gpu/d3d11_state.hpp"

#include "../../common/util/log.hpp"

#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <cstring>
#include <utility>

namespace {

// ==================== Constants & Types ====================

constexpr bool kLog = true;
namespace Detail = record::gpu::detail;

struct ScaleTarget {
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> view;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> source;
    int width = 0;
    int height = 0;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
};

struct ScaleState {
    Microsoft::WRL::ComPtr<ID3D11Device> device;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;

    Microsoft::WRL::ComPtr<ID3D11VertexShader> vertexShader;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> pixelShader;
    Microsoft::WRL::ComPtr<ID3D11Buffer> constants;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> rasterizer;

    ScaleTarget horizontal;
    ScaleTarget final;

    Detail::SourceViewCache sourceCache;
    ID3D11ShaderResourceView* activeSourceView = nullptr;
    DXGI_FORMAT targetFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
    bool decodeSourceSrgb = false;
};

// POD-only draw descriptor so the SEH leaf contains zero C++ objects requiring unwinding.
struct ScalePassParams {
    ID3D11DeviceContext* context = nullptr;
    ID3D11VertexShader* vertexShader = nullptr;
    ID3D11PixelShader* pixelShader = nullptr;
    ID3D11Buffer* constants = nullptr;
    ID3D11RasterizerState* rasterizer = nullptr;
    ID3D11ShaderResourceView* sourceView = nullptr;
    ID3D11RenderTargetView* horizontalView = nullptr;
    ID3D11ShaderResourceView* horizontalSource = nullptr;
    ID3D11RenderTargetView* finalView = nullptr;
    int srcWidth = 0;
    int srcHeight = 0;
    int dstWidth = 0;
    int dstHeight = 0;
    bool hdr = false;
    bool decodeSourceSrgb = false;
};

// ==================== Internal State ====================

ScaleState scaleState;
int loggedSrcWidth = 0;
int loggedSrcHeight = 0;
int loggedDstWidth = 0;
int loggedDstHeight = 0;

// ==================== Implementation & Slices ====================

// -------------------- Device & Resource Setup --------------------

bool AcquireScaleDevice(void* sourceTexture) {
    bool invalidated = false;
    Microsoft::WRL::ComPtr<ID3D11Device> nextDevice = scaleState.device;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> nextContext = scaleState.context;
    const bool ok = Detail::AcquireDevice(sourceTexture, nextDevice, nextContext, &invalidated);
    if (invalidated) {
        Detail::ReleaseScaleResources();
    }
    if (!ok) return false;
    scaleState.device = std::move(nextDevice);
    scaleState.context = std::move(nextContext);
    return true;
}

bool EnsureProgram() {
    if (scaleState.vertexShader && scaleState.pixelShader && scaleState.rasterizer && scaleState.constants) {
        return true;
    }
    if (!scaleState.device) return false;

    DWORD vertexSize = 0;
    const void* vertexData = Detail::LoadShaderBlob(Detail::kShaderVertex, vertexSize);
    if (!vertexData ||
        FAILED(scaleState.device->CreateVertexShader(vertexData, vertexSize, nullptr, &scaleState.vertexShader))) {
        return false;
    }

    DWORD pixelSize = 0;
    const void* pixelData = Detail::LoadShaderBlob(Detail::kShaderPixelScale, pixelSize);
    if (!pixelData ||
        FAILED(scaleState.device->CreatePixelShader(pixelData, pixelSize, nullptr, &scaleState.pixelShader))) {
        return false;
    }

    D3D11_BUFFER_DESC bufferDesc{};
    bufferDesc.ByteWidth = 32;
    bufferDesc.Usage = D3D11_USAGE_DYNAMIC;
    bufferDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    bufferDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(scaleState.device->CreateBuffer(&bufferDesc, nullptr, &scaleState.constants))) {
        return false;
    }

    return Detail::CreateFullscreenRasterizer(scaleState.device.Get(), scaleState.rasterizer);
}

bool EnsureTarget(ScaleTarget& target, int width, int height, DXGI_FORMAT format, bool needSrv) {
    if (target.texture && target.width == width && target.height == height && target.format == format &&
        (!needSrv || target.source)) {
        return true;
    }

    target = {};

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = static_cast<UINT>(width);
    desc.Height = static_cast<UINT>(height);
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = format;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(scaleState.device->CreateTexture2D(&desc, nullptr, &target.texture))) return false;
    if (FAILED(scaleState.device->CreateRenderTargetView(target.texture.Get(), nullptr, &target.view))) {
        return false;
    }
    if (needSrv && FAILED(scaleState.device->CreateShaderResourceView(target.texture.Get(), nullptr, &target.source))) {
        return false;
    }

    target.width = width;
    target.height = height;
    target.format = format;
    return true;
}

bool EnsureSourceView(void* sourceTexture, int srcWidth, int srcHeight, bool highPrecisionSdr) {
    if (!sourceTexture) return false;
    auto* source = static_cast<ID3D11Texture2D*>(sourceTexture);
    D3D11_TEXTURE2D_DESC srcDesc{};
    source->GetDesc(&srcDesc);
    const bool isHdr = Detail::IsHdrFloatFormat(srcDesc.Format);
    if (!Detail::IsSupportedSourceTextureFormat(srcDesc.Format, isHdr) || srcDesc.SampleDesc.Count != 1 ||
        srcDesc.MipLevels != 1 || srcDesc.ArraySize != 1 || srcDesc.Width != static_cast<UINT>(srcWidth) ||
        srcDesc.Height != static_cast<UINT>(srcHeight)) {
        return false;
    }

    if (isHdr) {
        scaleState.targetFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
    } else if (highPrecisionSdr) {
        scaleState.targetFormat = DXGI_FORMAT_R16G16B16A16_UNORM;
    } else {
        scaleState.targetFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
    }

    const DXGI_FORMAT srvFormat = Detail::ResolveShaderViewFormat(srcDesc.Format, /*preferSrgb=*/true);
    // Hardware _SRGB SRVs decode 8-bit sRGB on texture fetch; only UNORM16 / concrete UNORM need shader decode.
    scaleState.decodeSourceSrgb = !isHdr && !Detail::IsHardwareSrgbFormat(srvFormat);

    return scaleState.sourceCache.Acquire(
        scaleState.device.Get(), source, srcDesc, scaleState.activeSourceView, /*logFailure=*/true,
        /*preferSrgb=*/true
    );
}

// -------------------- Pass Execution --------------------

float AxisFilterScale(int srcSize, int dstSize) {
    return srcSize > dstSize ? static_cast<float>(srcSize) / static_cast<float>(dstSize) : 1.0f;
}

bool RenderScalePassRaw(
    const ScalePassParams& params, ID3D11RenderTargetView* target, ID3D11ShaderResourceView* source, UINT width,
    UINT height, float axisX, float axisY, float srcSize, float filterScale, float clampMin, float clampMax,
    bool decodeSrgb, bool encodeSrgb
) {
    const float constants[8] = {
        axisX, axisY, srcSize, filterScale, clampMin, clampMax, decodeSrgb ? 1.0f : 0.0f, encodeSrgb ? 1.0f : 0.0f,
    };
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(params.context->Map(params.constants, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)) || !mapped.pData) {
        return false;
    }
    std::memcpy(mapped.pData, constants, sizeof(constants));
    params.context->Unmap(params.constants, 0);

    Detail::BindAndDrawFullscreen(
        params.context, target, width, height, params.vertexShader, params.pixelShader, params.rasterizer, source,
        nullptr, params.constants
    );
    return true;
}

bool RenderTwoPassRaw(const ScalePassParams& params) {
    constexpr float kHalfMin = -65504.0f;
    constexpr float kHalfMax = 65504.0f;
    const float vMax = params.hdr ? 65504.0f : 1.0f;
    const bool encodeSdr = !params.hdr;
    if (params.srcWidth == params.dstWidth) {
        return RenderScalePassRaw(
            params, params.finalView, params.sourceView, static_cast<UINT>(params.dstWidth),
            static_cast<UINT>(params.dstHeight), 0.0f, 1.0f, static_cast<float>(params.srcHeight),
            AxisFilterScale(params.srcHeight, params.dstHeight), 0.0f, vMax, params.decodeSourceSrgb, encodeSdr
        );
    }
    if (params.srcHeight == params.dstHeight) {
        return RenderScalePassRaw(
            params, params.finalView, params.sourceView, static_cast<UINT>(params.dstWidth),
            static_cast<UINT>(params.dstHeight), 1.0f, 0.0f, static_cast<float>(params.srcWidth),
            AxisFilterScale(params.srcWidth, params.dstWidth), 0.0f, vMax, params.decodeSourceSrgb, encodeSdr
        );
    }
    if (!RenderScalePassRaw(
            params, params.horizontalView, params.sourceView, static_cast<UINT>(params.dstWidth),
            static_cast<UINT>(params.srcHeight), 1.0f, 0.0f, static_cast<float>(params.srcWidth),
            AxisFilterScale(params.srcWidth, params.dstWidth), kHalfMin, kHalfMax, params.decodeSourceSrgb, false
        )) {
        return false;
    }
    return RenderScalePassRaw(
        params, params.finalView, params.horizontalSource, static_cast<UINT>(params.dstWidth),
        static_cast<UINT>(params.dstHeight), 0.0f, 1.0f, static_cast<float>(params.srcHeight),
        AxisFilterScale(params.srcHeight, params.dstHeight), 0.0f, vMax, false, encodeSdr
    );
}

bool RenderTwoPassWithSeh(const ScalePassParams& params) {
    __try {
        return RenderTwoPassRaw(params);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

const wchar_t* TargetFormatName(DXGI_FORMAT format) {
    if (format == DXGI_FORMAT_R16G16B16A16_FLOAT) return L"fp16";
    if (format == DXGI_FORMAT_R16G16B16A16_UNORM) return L"unorm16";
    return L"unorm8";
}

} // namespace

namespace record::gpu {

namespace detail {

void ReleaseScaleResources() {
    scaleState = {};
    loggedSrcWidth = 0;
    loggedSrcHeight = 0;
    loggedDstWidth = 0;
    loggedDstHeight = 0;
}

} // namespace detail

// ==================== Public API ====================

bool ScaleImage(
    void* sourceTexture, int srcWidth, int srcHeight, int dstWidth, int dstHeight, void** outTexture,
    bool highPrecisionSdr
) {
    if (!outTexture || !sourceTexture || srcWidth <= 0 || srcHeight <= 0 || dstWidth <= 0 || dstHeight <= 0) {
        return false;
    }
    if (srcWidth == dstWidth && srcHeight == dstHeight) {
        *outTexture = sourceTexture;
        return true;
    }

    if (!AcquireScaleDevice(sourceTexture)) return false;
    Detail::MultithreadEnterGuard mtGuard(scaleState.context.Get());
    if (!EnsureSourceView(sourceTexture, srcWidth, srcHeight, highPrecisionSdr)) return false;
    if (!EnsureProgram()) return false;
    const bool needTwoPass = srcWidth != dstWidth && srcHeight != dstHeight;
    if (needTwoPass &&
        !EnsureTarget(scaleState.horizontal, dstWidth, srcHeight, DXGI_FORMAT_R16G16B16A16_FLOAT, true)) {
        return false;
    }
    if (!EnsureTarget(scaleState.final, dstWidth, dstHeight, scaleState.targetFormat, false)) {
        return false;
    }

    const ScalePassParams passParams{
        .context = scaleState.context.Get(),
        .vertexShader = scaleState.vertexShader.Get(),
        .pixelShader = scaleState.pixelShader.Get(),
        .constants = scaleState.constants.Get(),
        .rasterizer = scaleState.rasterizer.Get(),
        .sourceView = scaleState.activeSourceView,
        .horizontalView = scaleState.horizontal.view.Get(),
        .horizontalSource = scaleState.horizontal.source.Get(),
        .finalView = scaleState.final.view.Get(),
        .srcWidth = srcWidth,
        .srcHeight = srcHeight,
        .dstWidth = dstWidth,
        .dstHeight = dstHeight,
        .hdr = scaleState.targetFormat == DXGI_FORMAT_R16G16B16A16_FLOAT,
        .decodeSourceSrgb = scaleState.decodeSourceSrgb,
    };

    bool passOk;
    {
        Detail::PipelineStateScope stateGuard(scaleState.context.Get());
        passOk = RenderTwoPassWithSeh(passParams);
    }
    if (!passOk) {
        log_write<kLog>(L"[record] scale: pass raised an exception\n");
        return false;
    }

    if (srcWidth != loggedSrcWidth || srcHeight != loggedSrcHeight || dstWidth != loggedDstWidth ||
        dstHeight != loggedDstHeight) {
        log_write<kLog>(
            L"[record] scale: {}x{} -> {}x{} ({})\n", srcWidth, srcHeight, dstWidth, dstHeight,
            TargetFormatName(scaleState.targetFormat)
        );
        loggedSrcWidth = srcWidth;
        loggedSrcHeight = srcHeight;
        loggedDstWidth = dstWidth;
        loggedDstHeight = dstHeight;
    }
    *outTexture = scaleState.final.texture.Get();
    return true;
}

} // namespace record::gpu
