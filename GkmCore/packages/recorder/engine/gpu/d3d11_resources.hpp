#pragma once

#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <cstddef>
#include <cstdint>

namespace record::gpu::detail {

using Microsoft::WRL::ComPtr;

enum ShaderId : int {
    kShaderVertex = 0,
    kShaderVertexFlip,
    kShaderPixelY,
    kShaderPixelUV,
    kShaderPixelY10,
    kShaderPixelUV10,
    kShaderPixelScale,
    kShaderPixelMrt,
    kShaderPixelMrt10,
    kShaderPixelYHdr10,
    kShaderPixelUVHdr10,
    kShaderPixelMrtHdr10,
    kShaderCSHdr10,
};

const void* LoadShaderBlob(int id, DWORD& size);

// Four-slot SRV cache to prevent thrashing on triple-buffered swapchains and alternating targets.
class SourceViewCache {
public:
    bool Acquire(
        ID3D11Device* device, ID3D11Texture2D* source, const D3D11_TEXTURE2D_DESC& desc,
        ID3D11ShaderResourceView*& outView, bool logFailure = false, bool preferSrgb = false
    );
    void Reset();

private:
    static constexpr int kSlotCount = 4;

    struct Slot {
        ComPtr<ID3D11ShaderResourceView> view;
        void* texture = nullptr;
        UINT width = 0;
        UINT height = 0;
        DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
        bool srgb = false;
    };

    Slot slots_[kSlotCount]{};
    int nextSlot_ = 0;
};

bool CreateLinearSampler(ID3D11Device* device, ComPtr<ID3D11SamplerState>& sampler);
bool CreateFullscreenRasterizer(ID3D11Device* device, ComPtr<ID3D11RasterizerState>& rasterizer);

bool CreateGpuTargetPlane(
    ID3D11Device* device, DXGI_FORMAT format, UINT width, UINT height, bool withUav, ComPtr<ID3D11Texture2D>& texture,
    ComPtr<ID3D11RenderTargetView>& rtv, ComPtr<ID3D11UnorderedAccessView>* uav = nullptr
);
bool CreateStagingPlane(
    ID3D11Device* device, DXGI_FORMAT format, UINT width, UINT height, ComPtr<ID3D11Texture2D>& texture
);

bool CopyStagingPlaneBytesWithSeh(
    uint8_t* destination, const uint8_t* source, size_t rowBytes, size_t sourcePitch, int rows
);

struct StagingPlaneRead {
    ID3D11Texture2D* stagingTexture = nullptr;
    size_t rowBytes = 0;
    int rows = 0;
    uint8_t* destination = nullptr;
};

bool MapAndCopyStagingPlanes(
    ID3D11Device* device, ID3D11DeviceContext* context, const StagingPlaneRead* planes, size_t planeCount
);

bool IsHdrFloatFormat(DXGI_FORMAT format);
bool IsHardwareSrgbFormat(DXGI_FORMAT format);
DXGI_FORMAT ResolveShaderViewFormat(DXGI_FORMAT format, bool preferSrgb = false);
bool IsSupportedSourceTextureFormat(DXGI_FORMAT format, bool hdr);
bool SupportsHdrComputeUav(ID3D11Device* device);

} // namespace record::gpu::detail

namespace record::gpu {

inline bool IsSupportedSourceTextureFormat(DXGI_FORMAT format, bool hdr) {
    return detail::IsSupportedSourceTextureFormat(format, hdr);
}

} // namespace record::gpu
