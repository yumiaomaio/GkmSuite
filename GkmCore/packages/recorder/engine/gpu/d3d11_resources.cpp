/**
 * @file d3d11_resources.cpp
 * @brief Embedded DXBC shader lookup, SRV caching, D3D11 target/staging plane creation, and staging readback helpers.
 *
 * Key Mechanisms:
 * - Maps ShaderId enum values directly to fxc-generated static DXBC byte arrays.
 * - Resolves TYPELESS/SRGB formats to shader-compatible views and verifies UAV typed-store support for HDR10 CS.
 * - Guards staging Map()/memcpy() copies with POD-only SEH so transient GPU removal never leaves planes mapped.
 */
#include "recorder/engine/gpu/d3d11_resources.hpp"

#include "../../common/util/log.hpp"

#include <cstring>
#include <span>

#include "dxbc/VSMain.h"
#include "dxbc/VSMainFlip.h"
#include "dxbc/PSY.h"
#include "dxbc/PSUV.h"
#include "dxbc/PSY10.h"
#include "dxbc/PSUV10.h"
#include "dxbc/PSScale.h"
#include "dxbc/PSMrt.h"
#include "dxbc/PSMrt10.h"
#include "dxbc/PSYHdr10.h"
#include "dxbc/PSUVHdr10.h"
#include "dxbc/PSMrtHdr10.h"
#include "dxbc/CSHdr10.h"

namespace record::gpu::detail {

namespace {

// ==================== Constants & Helpers ====================

constexpr bool kLog = true;

constexpr std::span<const unsigned char> LookupShaderBytecode(ShaderId id) {
    switch (id) {
    case kShaderVertex:
        return kShader_VSMain;
    case kShaderVertexFlip:
        return kShader_VSMainFlip;
    case kShaderPixelY:
        return kShader_PSY;
    case kShaderPixelUV:
        return kShader_PSUV;
    case kShaderPixelY10:
        return kShader_PSY10;
    case kShaderPixelUV10:
        return kShader_PSUV10;
    case kShaderPixelScale:
        return kShader_PSScale;
    case kShaderPixelMrt:
        return kShader_PSMrt;
    case kShaderPixelMrt10:
        return kShader_PSMrt10;
    case kShaderPixelYHdr10:
        return kShader_PSYHdr10;
    case kShaderPixelUVHdr10:
        return kShader_PSUVHdr10;
    case kShaderPixelMrtHdr10:
        return kShader_PSMrtHdr10;
    case kShaderCSHdr10:
        return kShader_CSHdr10;
    }
    return {};
}

} // namespace

// ==================== Implementation & Slices ====================

// -------------------- Shader Blobs & SRV Cache --------------------

const void* LoadShaderBlob(int id, DWORD& size) {
    const auto bytecode = LookupShaderBytecode(static_cast<ShaderId>(id));
    if (bytecode.empty()) {
        size = 0;
        log_write<kLog>(L"[record] shader {} is missing\n", id);
        return nullptr;
    }
    size = static_cast<DWORD>(bytecode.size());
    return bytecode.data();
}

bool SourceViewCache::Acquire(
    ID3D11Device* device, ID3D11Texture2D* source, const D3D11_TEXTURE2D_DESC& desc, ID3D11ShaderResourceView*& outView,
    bool logFailure, bool preferSrgb
) {
    outView = nullptr;
    if (!device || !source) return false;

    for (const auto& slot: slots_) {
        if (slot.texture == source && slot.width == desc.Width && slot.height == desc.Height &&
            slot.format == desc.Format && slot.srgb == preferSrgb && slot.view) {
            outView = slot.view.Get();
            return true;
        }
    }

    Slot& slot = slots_[nextSlot_];
    nextSlot_ = (nextSlot_ + 1) % kSlotCount;
    slot = {};

    D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
    srvDesc.Format = ResolveShaderViewFormat(desc.Format, preferSrgb);
    srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    srvDesc.Texture2D.MipLevels = 1;
    const HRESULT srvHr = device->CreateShaderResourceView(source, &srvDesc, &slot.view);
    if (FAILED(srvHr)) {
        if (logFailure) {
            const HRESULT removed = device->GetDeviceRemovedReason();
            log_write<kLog>(
                L"[record] SourceViewCache CreateSRV failed: hr=0x{:08X} removed=0x{:08X} fmt={} srvFmt={}\n",
                static_cast<uint32_t>(srvHr), static_cast<uint32_t>(removed), static_cast<int>(desc.Format),
                static_cast<int>(srvDesc.Format)
            );
        }
        return false;
    }

    slot.texture = source;
    slot.width = desc.Width;
    slot.height = desc.Height;
    slot.format = desc.Format;
    slot.srgb = preferSrgb;
    outView = slot.view.Get();
    return true;
}

void SourceViewCache::Reset() {
    for (auto& slot: slots_) {
        slot = {};
    }
    nextSlot_ = 0;
}

// -------------------- D3D11 Object & Plane Creation --------------------

bool CreateLinearSampler(ID3D11Device* device, ComPtr<ID3D11SamplerState>& sampler) {
    if (sampler) return true;

    const D3D11_SAMPLER_DESC desc{
        .Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR,
        .AddressU = D3D11_TEXTURE_ADDRESS_CLAMP,
        .AddressV = D3D11_TEXTURE_ADDRESS_CLAMP,
        .AddressW = D3D11_TEXTURE_ADDRESS_CLAMP,
        .ComparisonFunc = D3D11_COMPARISON_NEVER,
        .MaxLOD = D3D11_FLOAT32_MAX,
    };
    return SUCCEEDED(device->CreateSamplerState(&desc, &sampler));
}

bool CreateFullscreenRasterizer(ID3D11Device* device, ComPtr<ID3D11RasterizerState>& rasterizer) {
    if (rasterizer) return true;

    const D3D11_RASTERIZER_DESC desc{
        .FillMode = D3D11_FILL_SOLID,
        .CullMode = D3D11_CULL_NONE,
        .DepthClipEnable = TRUE,
        .ScissorEnable = FALSE,
    };
    return SUCCEEDED(device->CreateRasterizerState(&desc, &rasterizer));
}

bool CreateGpuTargetPlane(
    ID3D11Device* device, DXGI_FORMAT format, UINT width, UINT height, bool withUav, ComPtr<ID3D11Texture2D>& texture,
    ComPtr<ID3D11RenderTargetView>& rtv, ComPtr<ID3D11UnorderedAccessView>* uav
) {
    if (!device) return false;
    texture.Reset();
    rtv.Reset();
    if (uav) uav->Reset();

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = format;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags =
        D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE | (withUav ? D3D11_BIND_UNORDERED_ACCESS : 0u);
    if (FAILED(device->CreateTexture2D(&desc, nullptr, &texture))) return false;
    if (FAILED(device->CreateRenderTargetView(texture.Get(), nullptr, &rtv))) {
        texture.Reset();
        return false;
    }
    if (withUav && uav) {
        if (FAILED(device->CreateUnorderedAccessView(texture.Get(), nullptr, uav->GetAddressOf()))) {
            uav->Reset();
        }
    }
    return true;
}

bool CreateStagingPlane(
    ID3D11Device* device, DXGI_FORMAT format, UINT width, UINT height, ComPtr<ID3D11Texture2D>& texture
) {
    if (!device) return false;
    texture.Reset();

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = format;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    return SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &texture));
}

// -------------------- Staging Readback & Format Predicates --------------------

bool CopyStagingPlaneBytesWithSeh(
    uint8_t* destination, const uint8_t* source, size_t rowBytes, size_t sourcePitch, int rows
) {
    __try {
        if (sourcePitch == rowBytes) {
            std::memcpy(destination, source, rowBytes * static_cast<size_t>(rows));
        } else {
            for (int row = 0; row < rows; ++row) {
                std::memcpy(
                    destination + static_cast<size_t>(row) * rowBytes, source + static_cast<size_t>(row) * sourcePitch,
                    rowBytes
                );
            }
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool MapAndCopyStagingPlanes(
    ID3D11Device* device, ID3D11DeviceContext* context, const StagingPlaneRead* planes, size_t planeCount
) {
    if (!context || !planes || planeCount == 0 || planeCount > 3) return false;

    D3D11_MAPPED_SUBRESOURCE mapped[3]{};
    size_t mappedCount = 0;
    for (size_t i = 0; i < planeCount; ++i) {
        const HRESULT mapHr = context->Map(planes[i].stagingTexture, 0, D3D11_MAP_READ, 0, &mapped[i]);
        if (FAILED(mapHr)) {
            const HRESULT removed = device ? device->GetDeviceRemovedReason() : S_OK;
            log_write<kLog>(
                L"[record] Staging Map failed (plane {}): hr=0x{:08X} removed=0x{:08X}\n", i,
                static_cast<uint32_t>(mapHr), static_cast<uint32_t>(removed)
            );
            for (size_t j = 0; j < mappedCount; ++j) {
                context->Unmap(planes[j].stagingTexture, 0);
            }
            return false;
        }
        ++mappedCount;
    }

    bool copyOk = true;
    for (size_t i = 0; i < planeCount; ++i) {
        if (!mapped[i].pData || static_cast<size_t>(mapped[i].RowPitch) < planes[i].rowBytes ||
            !CopyStagingPlaneBytesWithSeh(
                planes[i].destination, static_cast<const uint8_t*>(mapped[i].pData), planes[i].rowBytes,
                static_cast<size_t>(mapped[i].RowPitch), planes[i].rows
            )) {
            copyOk = false;
            break;
        }
    }

    for (size_t i = 0; i < mappedCount; ++i) {
        context->Unmap(planes[i].stagingTexture, 0);
    }
    if (!copyOk) {
        log_write<kLog>(L"[record] Staging plane copy failed or faulted\n");
    }
    return copyOk;
}

bool IsHdrFloatFormat(DXGI_FORMAT format) {
    return format == DXGI_FORMAT_R16G16B16A16_FLOAT || format == DXGI_FORMAT_R16G16B16A16_TYPELESS ||
        format == DXGI_FORMAT_R11G11B10_FLOAT;
}

bool IsHardwareSrgbFormat(DXGI_FORMAT format) {
    return format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
}

DXGI_FORMAT ResolveShaderViewFormat(DXGI_FORMAT format, bool preferSrgb) {
    switch (format) {
    case DXGI_FORMAT_R8G8B8A8_TYPELESS:
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
        return preferSrgb ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : DXGI_FORMAT_R8G8B8A8_UNORM;
    case DXGI_FORMAT_R8G8B8A8_UNORM:
        return DXGI_FORMAT_R8G8B8A8_UNORM;
    case DXGI_FORMAT_B8G8R8A8_TYPELESS:
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
        return preferSrgb ? DXGI_FORMAT_B8G8R8A8_UNORM_SRGB : DXGI_FORMAT_B8G8R8A8_UNORM;
    case DXGI_FORMAT_B8G8R8A8_UNORM:
        return DXGI_FORMAT_B8G8R8A8_UNORM;
    case DXGI_FORMAT_R16G16B16A16_UNORM:
        return DXGI_FORMAT_R16G16B16A16_UNORM;
    case DXGI_FORMAT_R16G16B16A16_TYPELESS:
    case DXGI_FORMAT_R16G16B16A16_FLOAT:
        return DXGI_FORMAT_R16G16B16A16_FLOAT;
    case DXGI_FORMAT_R11G11B10_FLOAT:
        return DXGI_FORMAT_R11G11B10_FLOAT;
    default:
        return format;
    }
}

bool IsSupportedSourceTextureFormat(DXGI_FORMAT format, bool hdr) {
    if (hdr) {
        return IsHdrFloatFormat(format);
    }
    return format == DXGI_FORMAT_R8G8B8A8_UNORM || format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ||
        format == DXGI_FORMAT_R8G8B8A8_TYPELESS || format == DXGI_FORMAT_B8G8R8A8_UNORM ||
        format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB || format == DXGI_FORMAT_B8G8R8A8_TYPELESS ||
        format == DXGI_FORMAT_R16G16B16A16_UNORM;
}

bool SupportsHdrComputeUav(ID3D11Device* device) {
    if (!device) return false;
    auto checkStore = [device](DXGI_FORMAT format) {
        D3D11_FEATURE_DATA_FORMAT_SUPPORT2 support{};
        support.InFormat = format;
        if (FAILED(device->CheckFeatureSupport(D3D11_FEATURE_FORMAT_SUPPORT2, &support, sizeof(support)))) {
            return false;
        }
        return (support.OutFormatSupport2 & D3D11_FORMAT_SUPPORT2_UAV_TYPED_STORE) != 0;
    };
    return checkStore(DXGI_FORMAT_R16_UNORM) && checkStore(DXGI_FORMAT_R16G16_UNORM);
}

} // namespace record::gpu::detail
