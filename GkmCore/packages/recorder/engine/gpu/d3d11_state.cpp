/**
 * @file d3d11_state.cpp
 * @brief D3D11 device acquisition, immediate-context locking, pipeline state guards, and fullscreen/compute dispatch.
 *
 * Key Mechanisms:
 * - Saves and restores immediate-context D3D11 state (PS/VS/GS/HS/DS/CS and OM RTVs/UAVs) via RAII ComPtrs.
 * - Tracks a thread-local active context in FrameGpuScope so nested GPU passes skip redundant locks and state saves.
 * - Detects stale or removed D3D11 devices on every AcquireDevice call before reusing cached resources.
 */
#include "recorder/engine/gpu/d3d11_state.hpp"

#include "../../common/util/log.hpp"

#include <algorithm>
#include <cstdint>

namespace record::gpu::detail {

namespace {

// ==================== Internal State ====================

constexpr bool kLog = true;
thread_local ID3D11DeviceContext* activeFrameContext = nullptr;

// ==================== Implementation & Slices ====================

// -------------------- Fullscreen & Compute Dispatch --------------------

bool IsActiveFrameContext(const ID3D11DeviceContext* context) {
    return context != nullptr && activeFrameContext == context;
}

void BindFullscreenPipeline(
    ID3D11DeviceContext* context, UINT width, UINT height, ID3D11VertexShader* vertexShader,
    ID3D11PixelShader* pixelShader, ID3D11RasterizerState* rasterizer, ID3D11ShaderResourceView* source,
    ID3D11SamplerState* sampler, ID3D11Buffer* constants
) {
    D3D11_VIEWPORT viewport{};
    viewport.Width = static_cast<float>(width);
    viewport.Height = static_cast<float>(height);
    viewport.MaxDepth = 1.0f;
    context->RSSetViewports(1, &viewport);

    context->IASetInputLayout(nullptr);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(vertexShader, nullptr, 0);
    context->HSSetShader(nullptr, nullptr, 0);
    context->DSSetShader(nullptr, nullptr, 0);
    context->GSSetShader(nullptr, nullptr, 0);
    context->PSSetShader(pixelShader, nullptr, 0);

    // Neutralize Unity's leftover pipeline state: opaque blend, no depth, no scissor.
    context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFFu);
    context->OMSetDepthStencilState(nullptr, 0);
    context->RSSetState(rasterizer);

    ID3D11ShaderResourceView* sources[] = {source};
    context->PSSetShaderResources(0, 1, sources);
    if (sampler) {
        ID3D11SamplerState* samplers[] = {sampler};
        context->PSSetSamplers(0, 1, samplers);
    }
    if (constants) {
        ID3D11Buffer* buffers[] = {constants};
        context->PSSetConstantBuffers(0, 1, buffers);
    }
}

} // namespace

// -------------------- Context Guards & Pipeline State --------------------

PipelineStateScope::PipelineStateScope(ID3D11DeviceContext* context) {
    if (!context || IsActiveFrameContext(context)) return;
    context_ = context;

    ID3D11RenderTargetView* rawRtvs[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
    ID3D11DepthStencilView* rawDsv = nullptr;
    ID3D11UnorderedAccessView* rawUavs[D3D11_PS_CS_UAV_REGISTER_COUNT] = {};
    context_->OMGetRenderTargetsAndUnorderedAccessViews(
        D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, rawRtvs, &rawDsv, 0, D3D11_PS_CS_UAV_REGISTER_COUNT, rawUavs
    );
    for (UINT i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i) {
        renderTargets_[i].Attach(rawRtvs[i]);
    }
    depthStencil_.Attach(rawDsv);
    for (UINT i = 0; i < D3D11_PS_CS_UAV_REGISTER_COUNT; ++i) {
        uavs_[i].Attach(rawUavs[i]);
    }

    viewportCount_ = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
    context_->RSGetViewports(&viewportCount_, viewports_);
    context_->RSGetState(&rasterizer_);
    context_->OMGetBlendState(&blendState_, blendFactor_, &sampleMask_);
    context_->OMGetDepthStencilState(&depthStencilState_, &stencilRef_);
    context_->IAGetInputLayout(&inputLayout_);
    context_->IAGetPrimitiveTopology(&topology_);
    context_->VSGetShader(&vertexShader_, nullptr, nullptr);
    context_->HSGetShader(&hullShader_, nullptr, nullptr);
    context_->DSGetShader(&domainShader_, nullptr, nullptr);
    context_->GSGetShader(&geometryShader_, nullptr, nullptr);
    context_->PSGetShader(&pixelShader_, nullptr, nullptr);
    context_->PSGetShaderResources(0, 1, &pixelSource_);
    context_->PSGetSamplers(0, 1, &pixelSampler_);
    context_->PSGetConstantBuffers(0, 1, &pixelConstants_);
    context_->CSGetShader(&computeShader_, nullptr, nullptr);
    context_->CSGetShaderResources(0, 1, &computeSource_);
    ID3D11UnorderedAccessView* rawCsUavs[2] = {};
    context_->CSGetUnorderedAccessViews(0, 2, rawCsUavs);
    computeUavs_[0].Attach(rawCsUavs[0]);
    computeUavs_[1].Attach(rawCsUavs[1]);
    context_->CSGetConstantBuffers(0, 1, &computeConstants_);
}

PipelineStateScope::~PipelineStateScope() {
    if (!context_) return;

    // Unbind our SRVs and CS UAVs first so restoring the caller's OM views cannot hit a hazard.
    ID3D11ShaderResourceView* nullSource = nullptr;
    context_->PSSetShaderResources(0, 1, &nullSource);
    context_->CSSetShaderResources(0, 1, &nullSource);
    ID3D11UnorderedAccessView* nullCsUavs[2] = {nullptr, nullptr};
    UINT keepCounts[2] = {0xFFFFFFFFu, 0xFFFFFFFFu};
    context_->CSSetUnorderedAccessViews(0, 2, nullCsUavs, keepCounts);

    ID3D11RenderTargetView* rtvPtrs[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
    UINT numRtvs = 0;
    for (UINT i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i) {
        rtvPtrs[i] = renderTargets_[i].Get();
        if (rtvPtrs[i]) numRtvs = i + 1;
    }

    ID3D11UnorderedAccessView* uavPtrs[D3D11_PS_CS_UAV_REGISTER_COUNT] = {};
    UINT firstUav = D3D11_PS_CS_UAV_REGISTER_COUNT;
    UINT lastUav = 0;
    for (UINT i = 0; i < D3D11_PS_CS_UAV_REGISTER_COUNT; ++i) {
        uavPtrs[i] = uavs_[i].Get();
        if (uavPtrs[i]) {
            if (firstUav == D3D11_PS_CS_UAV_REGISTER_COUNT) firstUav = i;
            lastUav = i + 1;
        }
    }

    if (lastUav > 0) {
        // In D3D11 OM, UAV slots follow RTV slots without overlap; 0xFFFFFFFF keeps hidden counters.
        const UINT uavStart = std::max(numRtvs, firstUav);
        const UINT numUavs = uavStart < D3D11_PS_CS_UAV_REGISTER_COUNT ? D3D11_PS_CS_UAV_REGISTER_COUNT - uavStart : 0;
        UINT initialCounts[D3D11_PS_CS_UAV_REGISTER_COUNT];
        for (UINT& count: initialCounts) {
            count = 0xFFFFFFFFu;
        }
        context_->OMSetRenderTargetsAndUnorderedAccessViews(
            numRtvs, rtvPtrs, depthStencil_.Get(), uavStart, numUavs, numUavs > 0 ? &uavPtrs[uavStart] : nullptr,
            numUavs > 0 ? initialCounts : nullptr
        );
    } else {
        context_->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, rtvPtrs, depthStencil_.Get());
    }

    context_->RSSetViewports(viewportCount_, viewports_);
    context_->RSSetState(rasterizer_.Get());
    context_->OMSetBlendState(blendState_.Get(), blendFactor_, sampleMask_);
    context_->OMSetDepthStencilState(depthStencilState_.Get(), stencilRef_);
    context_->IASetInputLayout(inputLayout_.Get());
    context_->IASetPrimitiveTopology(topology_);
    context_->VSSetShader(vertexShader_.Get(), nullptr, 0);
    context_->HSSetShader(hullShader_.Get(), nullptr, 0);
    context_->DSSetShader(domainShader_.Get(), nullptr, 0);
    context_->GSSetShader(geometryShader_.Get(), nullptr, 0);
    context_->PSSetShader(pixelShader_.Get(), nullptr, 0);

    ID3D11ShaderResourceView* sources[] = {pixelSource_.Get()};
    context_->PSSetShaderResources(0, 1, sources);
    ID3D11SamplerState* samplers[] = {pixelSampler_.Get()};
    context_->PSSetSamplers(0, 1, samplers);
    ID3D11Buffer* constants[] = {pixelConstants_.Get()};
    context_->PSSetConstantBuffers(0, 1, constants);

    context_->CSSetShader(computeShader_.Get(), nullptr, 0);
    ID3D11ShaderResourceView* csSources[] = {computeSource_.Get()};
    context_->CSSetShaderResources(0, 1, csSources);
    ID3D11UnorderedAccessView* csUavs[] = {computeUavs_[0].Get(), computeUavs_[1].Get()};
    context_->CSSetUnorderedAccessViews(0, 2, csUavs, keepCounts);
    ID3D11Buffer* csConstants[] = {computeConstants_.Get()};
    context_->CSSetConstantBuffers(0, 1, csConstants);
}

MultithreadEnterGuard::MultithreadEnterGuard(ID3D11DeviceContext* context) {
    if (!context || IsActiveFrameContext(context)) return;
    ComPtr<ID3D11Device> device;
    context->GetDevice(&device);
    if (!device) return;
    if (SUCCEEDED(device.As(&mt_)) && mt_) {
        if (!mt_->GetMultithreadProtected()) {
            mt_->SetMultithreadProtected(TRUE);
        }
        mt_->Enter();
    }
}

MultithreadEnterGuard::~MultithreadEnterGuard() {
    if (mt_) mt_->Leave();
}

// -------------------- Device Acquisition & Draw Dispatch --------------------

void EnsureMultithreadProtected(ID3D11Device* device) {
    if (!device) return;
    ComPtr<ID3D11Multithread> mt;
    if (SUCCEEDED(device->QueryInterface(__uuidof(ID3D11Multithread), reinterpret_cast<void**>(mt.GetAddressOf()))) &&
        mt && !mt->GetMultithreadProtected()) {
        mt->SetMultithreadProtected(TRUE);
    }
}

bool AcquireDevice(
    void* sourceTexture, ComPtr<ID3D11Device>& device, ComPtr<ID3D11DeviceContext>& context, bool* deviceInvalidated
) {
    if (deviceInvalidated) *deviceInvalidated = false;
    if (!sourceTexture) return false;

    auto* source = static_cast<ID3D11Texture2D*>(sourceTexture);
    ComPtr<ID3D11Device> current;
    source->GetDevice(&current);
    if (!current) {
        if (device || context) {
            device.Reset();
            context.Reset();
            if (deviceInvalidated) *deviceInvalidated = true;
        }
        return false;
    }

    const HRESULT removed = current->GetDeviceRemovedReason();
    if (removed != S_OK) {
        log_write<kLog>(L"[record] AcquireDevice: device removed (reason=0x{:08X})\n", static_cast<uint32_t>(removed));
        if (device || context) {
            device.Reset();
            context.Reset();
            if (deviceInvalidated) *deviceInvalidated = true;
        }
        return false;
    }

    if (device && current.Get() != device.Get()) {
        device.Reset();
        context.Reset();
        if (deviceInvalidated) *deviceInvalidated = true;
    }

    if (!device) {
        device = std::move(current);
    }
    EnsureMultithreadProtected(device.Get());
    if (!context) {
        device->GetImmediateContext(&context);
        if (!context) {
            device.Reset();
            if (deviceInvalidated) *deviceInvalidated = true;
            return false;
        }
    }
    return true;
}

void BindAndDrawFullscreen(
    ID3D11DeviceContext* context, ID3D11RenderTargetView* target, UINT width, UINT height,
    ID3D11VertexShader* vertexShader, ID3D11PixelShader* pixelShader, ID3D11RasterizerState* rasterizer,
    ID3D11ShaderResourceView* source, ID3D11SamplerState* sampler, ID3D11Buffer* constants
) {
    // Unbind SRV slot 0 before OMSetRenderTargets in case a prior pass read this target.
    ID3D11ShaderResourceView* nullSource = nullptr;
    context->PSSetShaderResources(0, 1, &nullSource);
    // OMSetRenderTargets also clears any previously bound OM UAVs.
    ID3D11RenderTargetView* views[] = {target};
    context->OMSetRenderTargets(1, views, nullptr);
    BindFullscreenPipeline(context, width, height, vertexShader, pixelShader, rasterizer, source, sampler, constants);
    context->Draw(3, 0);
}

void BindAndDrawFullscreenMrt(
    ID3D11DeviceContext* context, ID3D11RenderTargetView* const targets[3], UINT width, UINT height,
    ID3D11VertexShader* vertexShader, ID3D11PixelShader* pixelShader, ID3D11RasterizerState* rasterizer,
    ID3D11ShaderResourceView* source, ID3D11SamplerState* sampler, ID3D11Buffer* constants
) {
    ID3D11ShaderResourceView* nullSource = nullptr;
    context->PSSetShaderResources(0, 1, &nullSource);
    // OMSetRenderTargets also clears any previously bound OM UAVs.
    context->OMSetRenderTargets(3, targets, nullptr);
    BindFullscreenPipeline(context, width, height, vertexShader, pixelShader, rasterizer, source, sampler, constants);
    context->Draw(3, 0);
}

void BindAndDispatchCompute(
    ID3D11DeviceContext* context, ID3D11UnorderedAccessView* const uavs[2], ID3D11ComputeShader* computeShader,
    ID3D11ShaderResourceView* source, ID3D11Buffer* constants, UINT groupsX, UINT groupsY
) {
    // Detach OM render targets first in case an earlier pass in FrameGpuScope wrote `source`.
    context->OMSetRenderTargets(0, nullptr, nullptr);
    context->CSSetShader(computeShader, nullptr, 0);
    ID3D11ShaderResourceView* sources[] = {source};
    context->CSSetShaderResources(0, 1, sources);
    UINT initialCounts[2] = {0xFFFFFFFFu, 0xFFFFFFFFu};
    context->CSSetUnorderedAccessViews(0, 2, uavs, initialCounts);
    if (constants) {
        ID3D11Buffer* buffers[] = {constants};
        context->CSSetConstantBuffers(0, 1, buffers);
    }
    context->Dispatch(groupsX, groupsY, 1);

    // Clear CS bindings immediately so subsequent CopyResource or PS passes see no UAV/SRV hazard.
    ID3D11UnorderedAccessView* nullUavs[2] = {nullptr, nullptr};
    context->CSSetUnorderedAccessViews(0, 2, nullUavs, initialCounts);
    ID3D11ShaderResourceView* nullSource = nullptr;
    context->CSSetShaderResources(0, 1, &nullSource);
}

} // namespace record::gpu::detail

namespace record::gpu {

// ==================== Public API ====================

void FrameGpuScope::Enter(ID3D11DeviceContext* context) {
    if (!context || detail::IsActiveFrameContext(context)) return;
    prevContext_ = detail::activeFrameContext;
    contextRef_ = context;
    mtGuard_.emplace(context);
    stateScope_.emplace(context);
    activeContext_ = context;
    detail::activeFrameContext = context;
}

FrameGpuScope::FrameGpuScope(ID3D11DeviceContext* context) {
    Enter(context);
}

FrameGpuScope::FrameGpuScope(void* sourceTexture) {
    if (!sourceTexture) return;
    detail::ComPtr<ID3D11Device> device;
    detail::ComPtr<ID3D11DeviceContext> context;
    if (!detail::AcquireDevice(sourceTexture, device, context) || !context) return;
    Enter(context.Get());
}

FrameGpuScope::~FrameGpuScope() {
    if (activeContext_) {
        detail::activeFrameContext = prevContext_;
    }
}

void ReleaseSessionResources() {
    detail::ReleaseConvertResources();
    detail::ReleaseScaleResources();
}

} // namespace record::gpu
