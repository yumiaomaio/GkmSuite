#pragma once

#include <cstdint>

struct D3D11_TEXTURE2D_DESC;

namespace Render::UberHdr {

struct RenderTargetInfo {
    void* renderTexture = nullptr;
    void* nativeTexture = nullptr;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t dxgiFormat = 0;
};

struct CaptureSlot {
    void* renderTexture = nullptr;
    void* rtHandle = nullptr;
    void* rtGcHandle = nullptr;
    void* handleGcHandle = nullptr;
    void* nativeTexture = nullptr;
    int width = 0;
    int height = 0;
    bool ready = false;
};

struct UberConsumer {
    bool (*shouldCaptureFrame)() = nullptr;
    void (*onUberPost)(
        void* cmd, void* sourceHandle, void* material, int32_t passIndex, const RenderTargetInfo& sourceInfo, int width,
        int height
    ) = nullptr;
    void (*onFrameTick)() = nullptr;
};

void SetContinuousConsumer(const UberConsumer* consumer);
void SetOneShotConsumer(const UberConsumer* consumer);

bool TryReadTextureDesc(void* nativeTexture, D3D11_TEXTURE2D_DESC& desc);
RenderTargetInfo InspectRTHandle(void* rtHandle);
bool EnsureCaptureSlot(CaptureSlot& slot, int width, int height);
void ReleaseCaptureSlot(CaptureSlot& slot);
bool ReplayBlit(void* cmd, void* sourceHandle, void* destRTHandle, void* material, int32_t passIndex);

} // namespace Render::UberHdr
