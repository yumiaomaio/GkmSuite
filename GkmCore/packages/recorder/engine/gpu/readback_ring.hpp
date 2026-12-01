#pragma once

#include "recorder/engine/gpu/convert.hpp"
#include "recorder/engine/gpu/d3d11_state.hpp"

#include <cstdint>
#include <optional>
#include <vector>

namespace record::gpu {

enum class ReadbackKind {
    SemiPlanar,
    Yuv444,
    Rgba,
};

struct ReadbackRingConfig {
    ReadbackKind kind = ReadbackKind::SemiPlanar;
    int bitDepth = 8;
    int width = 0;
    int height = 0;
    // Applies to GPU shader conversion (SemiPlanar/Yuv444); Rgba copies the raw surface as-is.
    bool flipY = true;
    ConvertOptions options = {};
    int ringDepth = 3;
};

struct CompletedFrame {
    std::vector<uint8_t> data;
    int width = 0;
    int height = 0;
    int rowPitch = 0;
    int64_t timestampNs = 0;
};

// Multi-frame staging ring decoupling GPU CopyResource from CPU Map() to eliminate pipeline stalls.
class ReadbackRing {
public:
    static constexpr int kRingDepth = 3;

    ReadbackRing() = default;
    ~ReadbackRing();

    ReadbackRing(const ReadbackRing&) = delete;
    ReadbackRing& operator=(const ReadbackRing&) = delete;
    ReadbackRing(ReadbackRing&&) = delete;
    ReadbackRing& operator=(ReadbackRing&&) = delete;

    bool Configure(const ReadbackRingConfig& config);
    bool Submit(void* sourceTexture, int64_t timestampNs, std::optional<CompletedFrame>& completedOut);
    bool DrainNext(CompletedFrame& completedOut);
    void Reset();

    [[nodiscard]] bool IsConfigured() const { return configured_; }
    [[nodiscard]] int InFlightCount() const { return inFlight_; }
    [[nodiscard]] int RingDepth() const { return ringDepth_; }

private:
    struct RingSlot {
        detail::ComPtr<ID3D11Texture2D> planes[3];
        int64_t timestampNs = 0;
    };

    void ReleaseGpuState();
    bool EnsureTargets(void* sourceTexture);
    bool ReadbackSlot(const RingSlot& slot, CompletedFrame& outFrame) const;

    ReadbackRingConfig config_{};
    int ringDepth_ = kRingDepth;
    bool configured_ = false;
    bool targetsReady_ = false;
    bool hdrUavSupported_ = false;

    detail::ComPtr<ID3D11Device> device_;
    detail::ComPtr<ID3D11DeviceContext> context_;
    detail::ComPtr<ID3D11Texture2D> gpuTextures_[3];
    detail::ComPtr<ID3D11RenderTargetView> gpuRtvs_[3];
    detail::ComPtr<ID3D11UnorderedAccessView> gpuUavs_[2];

    std::vector<RingSlot> ring_;
    int writeIdx_ = 0;
    int readIdx_ = 0;
    int inFlight_ = 0;
};

} // namespace record::gpu
