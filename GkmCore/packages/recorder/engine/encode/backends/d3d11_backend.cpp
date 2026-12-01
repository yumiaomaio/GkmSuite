/**
 * @file d3d11_backend.cpp
 * @brief D3D11VA hardware-frame encoding backend and per-slice plane RTV cache.
 *
 * Key Mechanisms:
 * - Allocates D3D11VA NV12/P010 hardware frames via CreateD3d11FramesContext and caches Y/UV RTVs per texture slice.
 * - Scales source textures when needed and runs GPU color conversion directly into the pooled D3D11 frame views.
 */
#include "recorder/engine/encode/backends/d3d11_backend.hpp"

#include "../../../common/util/log.hpp"
#include "recorder/engine/encode/ffmpeg/d3d11_hwcontext.hpp"
#include "recorder/engine/encode/session_internal.hpp"
#include "recorder/engine/gpu/convert.hpp"

#include <utility>

extern "C" {
#include <libavutil/frame.h>
#include <libavutil/pixfmt.h>
}

namespace record::encode {

namespace {

// ==================== Constants & Helpers ====================

constexpr bool kLog = true;

bool CreatePlaneViews(ID3D11Device* device, ID3D11Texture2D* texture, intptr_t slice, int bitDepth, PlaneViews& views) {
    D3D11_TEXTURE2D_DESC desc{};
    texture->GetDesc(&desc);

    D3D11_RENDER_TARGET_VIEW_DESC yDesc{};
    yDesc.Format = bitDepth == 10 ? DXGI_FORMAT_R16_UNORM : DXGI_FORMAT_R8_UNORM;
    if (desc.ArraySize > 1) {
        yDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
        yDesc.Texture2DArray.MipSlice = 0;
        yDesc.Texture2DArray.FirstArraySlice = static_cast<UINT>(slice);
        yDesc.Texture2DArray.ArraySize = 1;
    } else {
        yDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
        yDesc.Texture2D.MipSlice = 0;
    }
    if (FAILED(device->CreateRenderTargetView(texture, &yDesc, &views.y))) return false;

    D3D11_RENDER_TARGET_VIEW_DESC uvDesc = yDesc;
    uvDesc.Format = bitDepth == 10 ? DXGI_FORMAT_R16G16_UNORM : DXGI_FORMAT_R8G8_UNORM;
    return SUCCEEDED(device->CreateRenderTargetView(texture, &uvDesc, &views.uv));
}

} // namespace

// ==================== Lifecycle & Frame Submission ====================

D3d11State::~D3d11State() {
    planeCache.clear();
    if (framesRef) av_buffer_unref(&framesRef);
    if (deviceRef) av_buffer_unref(&deviceRef);
}

bool StartD3d11Session(
    EncodeSession& session, Microsoft::WRL::ComPtr<ID3D11Device> device,
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> deviceContext, const ResolvedEncoderConfig& resolved,
    const std::wstring& path, const EncoderSettings& settings, int fps, const ColorProfile& color,
    AVDictionary** codecOptions, int32_t* statusOut
) {
    auto d3d11State = std::make_unique<D3d11State>();
    d3d11State->device = std::move(device);
    d3d11State->context = std::move(deviceContext);
    d3d11State->deviceRef = CreateD3d11DeviceContext(d3d11State->device.Get());
    if (!d3d11State->deviceRef) {
        log_write<kLog>(L"[record] avcodec: av_hwdevice_ctx_init failed\n");
        return FailStatus(statusOut, kStatusHwDeviceInit);
    }

    const AVPixelFormat frameFormat = resolved.bitDepth == 10 ? AV_PIX_FMT_P010 : AV_PIX_FMT_NV12;
    UINT acceptedBindFlags = 0;
    d3d11State->framesRef = CreateD3d11FramesContext(
        d3d11State->deviceRef, frameFormat, resolved.width, resolved.height, &acceptedBindFlags
    );
    if (!d3d11State->framesRef) {
        log_write<kLog>(L"[record] avcodec: no NV12/P010 bind-flag combination accepted\n");
        return FailStatus(statusOut, kStatusHwFramesInit);
    }
    log_write<kLog>(
        L"[record] avcodec: hw frames ready ({} {}x{}, bind=0x{:X})\n", resolved.bitDepth == 10 ? L"P010" : L"NV12",
        resolved.width, resolved.height, acceptedBindFlags
    );

    AVBufferRef* framesRef = d3d11State->framesRef;
    session.d3d11 = std::move(d3d11State);

    if (!OpenCodecAndMuxer(
            session, resolved.codec, resolved.encoderName.c_str(), path, settings.container, resolved.width,
            resolved.height, fps, AV_PIX_FMT_D3D11, resolved.bitDepth, color, AVCHROMA_LOC_CENTER, framesRef,
            codecOptions, statusOut, {settings.movflags, settings.ioBufferMb}
        )) {
        return false;
    }

    if (!session.frameWriter.Start(session.codecContext, session.packet, false)) {
        return FailStatus(statusOut, session.frameWriter.IsAbandoned() ? kStatusEngineWedged : kStatusCodecAlloc);
    }

    log_write<kLog>(
        L"[record] avcodec: recording started, encoder='{}' {}x{} @{}fps -> '{}'\n", utf8_to_wstr(resolved.encoderName),
        resolved.width, resolved.height, fps, MuxerOutputPath()
    );
    return true;
}

bool AppendD3d11Texture(EncodeSession& session, void* sourceTexture, int64_t timestampNs) {
    if (!session.d3d11 || !session.d3d11->framesRef) return false;

    AVFrame* frame = AcquireHwFrame(session, session.d3d11->framesRef, L"hw");
    if (!frame) return false;

    void* conversionSource = nullptr;
    if (!ScaleSourceIfNeeded(session, sourceTexture, conversionSource)) {
        av_frame_free(&frame);
        return false;
    }

    auto* texture = reinterpret_cast<ID3D11Texture2D*>(frame->data[0]);
    const intptr_t slice = reinterpret_cast<intptr_t>(frame->data[1]);
    PlaneViews& views = session.d3d11->planeCache[{texture, slice}];
    if ((!views.y || !views.uv) &&
        !CreatePlaneViews(session.d3d11->device.Get(), texture, slice, session.bitDepth, views)) {
        views = {};
        log_write<kLog>(L"[record] avcodec: plane view creation failed\n");
        av_frame_free(&frame);
        return false;
    }

    const gpu::ConvertOptions convertOptions = session.color.ToConvertOptions();
    if (!gpu::ConvertToPlanes(
            conversionSource, session.bitDepth, views.y.Get(), views.uv.Get(), session.width, session.height,
            kFlipSourceRows, convertOptions
        )) {
        log_write<kLog>(L"[record] avcodec: GPU conversion failed\n");
        av_frame_free(&frame);
        return false;
    }

    return EnqueueEncodedFrame(session, frame, timestampNs);
}

} // namespace record::encode
