/**
 * @file d3d11_hwcontext.cpp
 * @brief Shared D3D11VA hardware device and frames context initialization for encoding and probing.
 *
 * Key Mechanisms:
 * - Wraps an existing ID3D11Device with multithread protection while leaving device_context null for FFmpeg ownership.
 * - Probes driver-accepted D3D11 bind-flag combinations and verifies actual frame allocation before returning.
 */
#include "recorder/engine/encode/ffmpeg/d3d11_hwcontext.hpp"

#include "recorder/engine/gpu/d3d11_state.hpp"

extern "C" {
#include <libavutil/frame.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_d3d11va.h>
}

namespace record::encode {

// ==================== Public API ====================

AVBufferRef* CreateD3d11DeviceContext(ID3D11Device* device) {
    if (!device) return nullptr;
    gpu::detail::EnsureMultithreadProtected(device);
    AVBufferRef* deviceRef = av_hwdevice_ctx_alloc(AV_HWDEVICE_TYPE_D3D11VA);
    if (!deviceRef) return nullptr;

    auto* deviceContext = reinterpret_cast<AVHWDeviceContext*>(deviceRef->data);
    auto* d3d11 = static_cast<AVD3D11VADeviceContext*>(deviceContext->hwctx);
    d3d11->device = device;
    device->AddRef();
    d3d11->device_context = nullptr;
    d3d11->BindFlags = 0;
    if (av_hwdevice_ctx_init(deviceRef) < 0) {
        av_buffer_unref(&deviceRef);
        return nullptr;
    }
    return deviceRef;
}

AVBufferRef* CreateD3d11FramesContext(
    AVBufferRef* deviceRef, AVPixelFormat swFormat, int width, int height, UINT* acceptedBindFlags
) {
    if (!deviceRef) return nullptr;

    constexpr UINT bindAttempts[] = {
        D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET,
        D3D11_BIND_RENDER_TARGET,
    };
    for (UINT bindFlags: bindAttempts) {
        AVBufferRef* attempt = av_hwframe_ctx_alloc(deviceRef);
        if (!attempt) continue;
        auto* frames = reinterpret_cast<AVHWFramesContext*>(attempt->data);
        frames->format = AV_PIX_FMT_D3D11;
        frames->sw_format = swFormat;
        frames->width = width;
        frames->height = height;
        frames->initial_pool_size = 0;

        auto* framesHwctx = static_cast<AVD3D11VAFramesContext*>(frames->hwctx);
        framesHwctx->BindFlags = bindFlags;

        if (av_hwframe_ctx_init(attempt) >= 0) {
            AVFrame* testFrame = av_frame_alloc();
            const bool allocOk = testFrame && av_hwframe_get_buffer(attempt, testFrame, 0) >= 0;
            av_frame_free(&testFrame);
            if (allocOk) {
                if (acceptedBindFlags) *acceptedBindFlags = bindFlags;
                return attempt;
            }
        }
        av_buffer_unref(&attempt);
    }
    return nullptr;
}

} // namespace record::encode
