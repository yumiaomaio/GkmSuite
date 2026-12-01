#pragma once

#include <windows.h>
#include <d3d11.h>
#include <d3d11_4.h>
#include <wrl/client.h>

#include <cstddef>
#include <optional>

namespace record::gpu::detail {

using Microsoft::WRL::ComPtr;

class MultithreadEnterGuard {
public:
    explicit MultithreadEnterGuard(ID3D11DeviceContext* context);
    ~MultithreadEnterGuard();
    MultithreadEnterGuard(const MultithreadEnterGuard&) = delete;
    MultithreadEnterGuard& operator=(const MultithreadEnterGuard&) = delete;

private:
    ComPtr<ID3D11Multithread> mt_;
};

// Preserves the game's immediate-context pipeline state across fullscreen and compute passes.
class PipelineStateScope {
public:
    explicit PipelineStateScope(ID3D11DeviceContext* context);
    ~PipelineStateScope();

    PipelineStateScope(const PipelineStateScope&) = delete;
    PipelineStateScope& operator=(const PipelineStateScope&) = delete;
    PipelineStateScope(PipelineStateScope&&) = delete;
    PipelineStateScope& operator=(PipelineStateScope&&) = delete;

private:
    ID3D11DeviceContext* context_ = nullptr;
    ComPtr<ID3D11RenderTargetView> renderTargets_[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT];
    ComPtr<ID3D11DepthStencilView> depthStencil_;
    ComPtr<ID3D11UnorderedAccessView> uavs_[D3D11_PS_CS_UAV_REGISTER_COUNT];
    D3D11_VIEWPORT viewports_[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE] = {};
    UINT viewportCount_ = 0;
    ComPtr<ID3D11RasterizerState> rasterizer_;
    ComPtr<ID3D11BlendState> blendState_;
    FLOAT blendFactor_[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    UINT sampleMask_ = 0xFFFFFFFFu;
    ComPtr<ID3D11DepthStencilState> depthStencilState_;
    UINT stencilRef_ = 0;
    ComPtr<ID3D11InputLayout> inputLayout_;
    D3D11_PRIMITIVE_TOPOLOGY topology_ = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    ComPtr<ID3D11VertexShader> vertexShader_;
    ComPtr<ID3D11HullShader> hullShader_;
    ComPtr<ID3D11DomainShader> domainShader_;
    ComPtr<ID3D11GeometryShader> geometryShader_;
    ComPtr<ID3D11PixelShader> pixelShader_;
    ComPtr<ID3D11ShaderResourceView> pixelSource_;
    ComPtr<ID3D11SamplerState> pixelSampler_;
    ComPtr<ID3D11Buffer> pixelConstants_;
    ComPtr<ID3D11ComputeShader> computeShader_;
    ComPtr<ID3D11ShaderResourceView> computeSource_;
    ComPtr<ID3D11UnorderedAccessView> computeUavs_[2];
    ComPtr<ID3D11Buffer> computeConstants_;
};

void EnsureMultithreadProtected(ID3D11Device* device);
bool AcquireDevice(
    void* sourceTexture, ComPtr<ID3D11Device>& device, ComPtr<ID3D11DeviceContext>& context,
    bool* deviceInvalidated = nullptr
);

// POD-only draw/dispatch helpers; callers must hold MultithreadEnterGuard and PipelineStateScope outside SEH.
void BindAndDrawFullscreen(
    ID3D11DeviceContext* context, ID3D11RenderTargetView* target, UINT width, UINT height,
    ID3D11VertexShader* vertexShader, ID3D11PixelShader* pixelShader, ID3D11RasterizerState* rasterizer,
    ID3D11ShaderResourceView* source, ID3D11SamplerState* sampler, ID3D11Buffer* constants
);
void BindAndDrawFullscreenMrt(
    ID3D11DeviceContext* context, ID3D11RenderTargetView* const targets[3], UINT width, UINT height,
    ID3D11VertexShader* vertexShader, ID3D11PixelShader* pixelShader, ID3D11RasterizerState* rasterizer,
    ID3D11ShaderResourceView* source, ID3D11SamplerState* sampler, ID3D11Buffer* constants = nullptr
);
void BindAndDispatchCompute(
    ID3D11DeviceContext* context, ID3D11UnorderedAccessView* const uavs[2], ID3D11ComputeShader* computeShader,
    ID3D11ShaderResourceView* source, ID3D11Buffer* constants, UINT groupsX, UINT groupsY
);

void ReleaseScaleResources();
void ReleaseConvertResources();

} // namespace record::gpu::detail

namespace record::gpu {

// Re-entrant per-frame guard amortizing MultithreadEnterGuard and PipelineStateScope across passes.
class FrameGpuScope {
public:
    explicit FrameGpuScope(ID3D11DeviceContext* context);
    explicit FrameGpuScope(void* sourceTexture);
    FrameGpuScope(std::nullptr_t) = delete;
    ~FrameGpuScope();

    FrameGpuScope(const FrameGpuScope&) = delete;
    FrameGpuScope& operator=(const FrameGpuScope&) = delete;
    FrameGpuScope(FrameGpuScope&&) = delete;
    FrameGpuScope& operator=(FrameGpuScope&&) = delete;

private:
    void Enter(ID3D11DeviceContext* context);

    ID3D11DeviceContext* prevContext_ = nullptr;
    ID3D11DeviceContext* activeContext_ = nullptr;
    detail::ComPtr<ID3D11DeviceContext> contextRef_;
    std::optional<detail::MultithreadEnterGuard> mtGuard_;
    std::optional<detail::PipelineStateScope> stateScope_;
};

void ReleaseSessionResources();

} // namespace record::gpu
