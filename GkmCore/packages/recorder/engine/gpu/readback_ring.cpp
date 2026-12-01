/**
 * @file readback_ring.cpp
 * @brief Staging ring buffer for zero-stall GPU->CPU frame readback and single-frame bench helper.
 *
 * Key Mechanisms:
 * - Issues GPU conversion and all plane CopyResource calls into ring_[writeIdx] without flushing or mapping.
 * - Pops and maps ring_[readIdx] only once inFlight_ == ringDepth_, then drains remaining frames at stop.
 * - Uses CSHdr10 UAV targets for HDR 4:2:0 semi-planar readback when supported by the D3D11 device.
 */
#include "recorder/engine/gpu/readback_ring.hpp"

#include "../../common/util/log.hpp"
#include "recorder/engine/gpu/d3d11_resources.hpp"

#include <utility>

namespace record::gpu {

namespace {

// ==================== Constants & Internal State ====================

constexpr bool kLog = true;

} // namespace

// ==================== Public API ====================

ReadbackRing::~ReadbackRing() {
    Reset();
}

void ReadbackRing::ReleaseGpuState() {
    gpuUavs_[0].Reset();
    gpuUavs_[1].Reset();
    for (int i = 0; i < 3; ++i) {
        gpuRtvs_[i].Reset();
        gpuTextures_[i].Reset();
    }
    for (RingSlot& slot: ring_) {
        for (auto& plane: slot.planes) {
            plane.Reset();
        }
        slot.timestampNs = 0;
    }
    context_.Reset();
    device_.Reset();
    targetsReady_ = false;
    hdrUavSupported_ = false;
    writeIdx_ = 0;
    readIdx_ = 0;
    inFlight_ = 0;
}

bool ReadbackRing::Configure(const ReadbackRingConfig& config) {
    Reset();

    if (config.width <= 0 || config.height <= 0 || config.ringDepth < 1) return false;
    switch (config.kind) {
    case ReadbackKind::Rgba:
        if (config.options.hdr || config.bitDepth != 8) return false;
        break;
    case ReadbackKind::SemiPlanar:
        if (config.bitDepth != 8 && config.bitDepth != 10) return false;
        if (config.options.hdr && config.bitDepth != 10) return false;
        if (config.width < 2 || config.height < 2 || (config.width & 1) != 0 || (config.height & 1) != 0) {
            return false;
        }
        break;
    case ReadbackKind::Yuv444:
        if (config.bitDepth != 8 && config.bitDepth != 10) return false;
        if (config.options.hdr && config.bitDepth != 10) return false;
        break;
    }

    config_ = config;
    ringDepth_ = config.ringDepth;
    ring_.resize(static_cast<size_t>(ringDepth_));
    configured_ = true;
    return true;
}

bool ReadbackRing::EnsureTargets(void* sourceTexture) {
    bool invalidated = false;
    detail::ComPtr<ID3D11Device> nextDevice = device_;
    detail::ComPtr<ID3D11DeviceContext> nextContext = context_;
    const bool ok = detail::AcquireDevice(sourceTexture, nextDevice, nextContext, &invalidated);
    if (invalidated) {
        ReleaseGpuState();
    }
    if (!ok) return false;
    device_ = std::move(nextDevice);
    context_ = std::move(nextContext);

    auto* source = static_cast<ID3D11Texture2D*>(sourceTexture);
    D3D11_TEXTURE2D_DESC srcDesc{};
    source->GetDesc(&srcDesc);

    const bool dimsMatch = srcDesc.SampleDesc.Count == 1 && srcDesc.MipLevels == 1 && srcDesc.ArraySize == 1 &&
        srcDesc.Width == static_cast<UINT>(config_.width) && srcDesc.Height == static_cast<UINT>(config_.height);
    if (!dimsMatch) return false;

    const bool formatOk = config_.kind == ReadbackKind::Rgba
        ? (srcDesc.Format == DXGI_FORMAT_R8G8B8A8_TYPELESS || srcDesc.Format == DXGI_FORMAT_R8G8B8A8_UNORM)
        : detail::IsSupportedSourceTextureFormat(srcDesc.Format, config_.options.hdr);
    if (!formatOk) return false;

    if (targetsReady_) return true;

    const UINT w = static_cast<UINT>(config_.width);
    const UINT h = static_cast<UINT>(config_.height);

    if (config_.kind == ReadbackKind::Rgba) {
        for (RingSlot& slot: ring_) {
            if (!detail::CreateStagingPlane(device_.Get(), DXGI_FORMAT_R8G8B8A8_UNORM, w, h, slot.planes[0])) {
                ReleaseGpuState();
                return false;
            }
        }
        targetsReady_ = true;
        return true;
    }

    if (config_.kind == ReadbackKind::SemiPlanar) {
        hdrUavSupported_ = config_.bitDepth == 10 && detail::SupportsHdrComputeUav(device_.Get());
        const DXGI_FORMAT yFmt = config_.bitDepth == 10 ? DXGI_FORMAT_R16_UNORM : DXGI_FORMAT_R8_UNORM;
        const DXGI_FORMAT uvFmt = config_.bitDepth == 10 ? DXGI_FORMAT_R16G16_UNORM : DXGI_FORMAT_R8G8_UNORM;

        if (!detail::CreateGpuTargetPlane(
                device_.Get(), yFmt, w, h, hdrUavSupported_, gpuTextures_[0], gpuRtvs_[0], &gpuUavs_[0]
            ) ||
            !detail::CreateGpuTargetPlane(
                device_.Get(), uvFmt, w / 2, h / 2, hdrUavSupported_, gpuTextures_[1], gpuRtvs_[1], &gpuUavs_[1]
            )) {
            ReleaseGpuState();
            return false;
        }
        for (RingSlot& slot: ring_) {
            if (!detail::CreateStagingPlane(device_.Get(), yFmt, w, h, slot.planes[0]) ||
                !detail::CreateStagingPlane(device_.Get(), uvFmt, w / 2, h / 2, slot.planes[1])) {
                ReleaseGpuState();
                return false;
            }
        }
        targetsReady_ = true;
        return true;
    }

    const DXGI_FORMAT planeFmt = config_.bitDepth == 10 ? DXGI_FORMAT_R16_UNORM : DXGI_FORMAT_R8_UNORM;
    for (int i = 0; i < 3; ++i) {
        if (!detail::CreateGpuTargetPlane(device_.Get(), planeFmt, w, h, false, gpuTextures_[i], gpuRtvs_[i])) {
            ReleaseGpuState();
            return false;
        }
    }
    for (RingSlot& slot: ring_) {
        for (auto& plane: slot.planes) {
            if (!detail::CreateStagingPlane(device_.Get(), planeFmt, w, h, plane)) {
                ReleaseGpuState();
                return false;
            }
        }
    }
    targetsReady_ = true;
    return true;
}

bool ReadbackRing::ReadbackSlot(const RingSlot& slot, CompletedFrame& outFrame) const {
    outFrame.width = config_.width;
    outFrame.height = config_.height;
    outFrame.timestampNs = slot.timestampNs;

    if (config_.kind == ReadbackKind::Rgba) {
        const size_t rowBytes = static_cast<size_t>(config_.width) * 4;
        outFrame.rowPitch = static_cast<int>(rowBytes);
        outFrame.data.resize(rowBytes * static_cast<size_t>(config_.height));
        const detail::StagingPlaneRead plane{
            .stagingTexture = slot.planes[0].Get(),
            .rowBytes = rowBytes,
            .rows = config_.height,
            .destination = outFrame.data.data(),
        };
        return detail::MapAndCopyStagingPlanes(device_.Get(), context_.Get(), &plane, 1);
    }

    const size_t bytesPerSample = config_.bitDepth == 10 ? 2 : 1;
    const size_t rowBytes = static_cast<size_t>(config_.width) * bytesPerSample;
    outFrame.rowPitch = static_cast<int>(rowBytes);

    if (config_.kind == ReadbackKind::SemiPlanar) {
        const size_t yBytes = rowBytes * static_cast<size_t>(config_.height);
        const size_t uvBytes = rowBytes * static_cast<size_t>(config_.height / 2);
        outFrame.data.resize(yBytes + uvBytes);
        const detail::StagingPlaneRead planes[2] = {
            {
                .stagingTexture = slot.planes[0].Get(),
                .rowBytes = rowBytes,
                .rows = config_.height,
                .destination = outFrame.data.data(),
            },
            {
                .stagingTexture = slot.planes[1].Get(),
                .rowBytes = rowBytes,
                .rows = config_.height / 2,
                .destination = outFrame.data.data() + yBytes,
            },
        };
        return detail::MapAndCopyStagingPlanes(device_.Get(), context_.Get(), planes, 2);
    }

    const size_t planeBytes = rowBytes * static_cast<size_t>(config_.height);
    outFrame.data.resize(planeBytes * 3);
    detail::StagingPlaneRead planes[3]{};
    for (int i = 0; i < 3; ++i) {
        planes[i] = {
            .stagingTexture = slot.planes[i].Get(),
            .rowBytes = rowBytes,
            .rows = config_.height,
            .destination = outFrame.data.data() + static_cast<size_t>(i) * planeBytes,
        };
    }
    return detail::MapAndCopyStagingPlanes(device_.Get(), context_.Get(), planes, 3);
}

bool ReadbackRing::Submit(void* sourceTexture, int64_t timestampNs, std::optional<CompletedFrame>& completedOut) {
    completedOut.reset();
    if (!configured_ || !sourceTexture) return false;
    if (!EnsureTargets(sourceTexture)) return false;

    FrameGpuScope frameScope(context_.Get());

    if (inFlight_ == ringDepth_) {
        CompletedFrame popped;
        const bool readOk = ReadbackSlot(ring_[readIdx_], popped);
        readIdx_ = (readIdx_ + 1) % ringDepth_;
        --inFlight_;
        if (!readOk) {
            log_write<kLog>(L"[record] ReadbackRing: failed to read back completed slot\n");
            return false;
        }
        completedOut = std::move(popped);
    }

    RingSlot& dstSlot = ring_[writeIdx_];
    if (config_.kind == ReadbackKind::Rgba) {
        context_->CopyResource(dstSlot.planes[0].Get(), static_cast<ID3D11Texture2D*>(sourceTexture));
    } else if (config_.kind == ReadbackKind::SemiPlanar) {
        if (!detail::ConvertSemiPlanarToOwnedTargets(
                sourceTexture, config_.bitDepth, gpuRtvs_[0].Get(), gpuRtvs_[1].Get(), gpuUavs_[0].Get(),
                gpuUavs_[1].Get(), config_.width, config_.height, config_.flipY, config_.options
            )) {
            return false;
        }
        context_->CopyResource(dstSlot.planes[0].Get(), gpuTextures_[0].Get());
        context_->CopyResource(dstSlot.planes[1].Get(), gpuTextures_[1].Get());
    } else {
        ID3D11RenderTargetView* const views[3] = {
            gpuRtvs_[0].Get(),
            gpuRtvs_[1].Get(),
            gpuRtvs_[2].Get(),
        };
        if (!detail::Convert444ToOwnedTargets(
                sourceTexture, config_.bitDepth, views, config_.width, config_.height, config_.flipY, config_.options,
                /*flushForExternal=*/false
            )) {
            return false;
        }
        for (int i = 0; i < 3; ++i) {
            context_->CopyResource(dstSlot.planes[i].Get(), gpuTextures_[i].Get());
        }
    }

    dstSlot.timestampNs = timestampNs;
    writeIdx_ = (writeIdx_ + 1) % ringDepth_;
    ++inFlight_;
    return true;
}

bool ReadbackRing::DrainNext(CompletedFrame& completedOut) {
    if (inFlight_ <= 0 || !context_ || !targetsReady_) return false;
    detail::MultithreadEnterGuard mtGuard(context_.Get());
    const bool readOk = ReadbackSlot(ring_[readIdx_], completedOut);
    readIdx_ = (readIdx_ + 1) % ringDepth_;
    --inFlight_;
    return readOk;
}

void ReadbackRing::Reset() {
    ReleaseGpuState();
    ring_.clear();
    config_ = {};
    ringDepth_ = kRingDepth;
    configured_ = false;
}

} // namespace record::gpu
