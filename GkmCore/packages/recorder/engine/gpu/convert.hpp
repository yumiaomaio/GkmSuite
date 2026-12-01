#pragma once

#include <cstdint>

struct ID3D11RenderTargetView;
struct ID3D11UnorderedAccessView;

namespace record::gpu {

struct ConvertOptions {
    bool hdr = false;
    bool limitedRange = false;
    float hdrPaperWhiteNits = 203.0f;
    float hdrMaxNits = 4000.0f;
    bool hdrRollOff = true;
};

bool ConvertToPlanes(
    void* sourceTexture, int bitDepth, void* yPlaneView, void* uvPlaneView, int width, int height, bool flipY,
    const ConvertOptions& options = {}
);

// Textures are owned by the converter and exposed so CUDA interop can register them.
struct Plane444Targets {
    void* yView = nullptr; // ID3D11RenderTargetView*
    void* uView = nullptr;
    void* vView = nullptr;
    void* yTexture = nullptr; // ID3D11Texture2D*
    void* uTexture = nullptr;
    void* vTexture = nullptr;
};

bool Prepare444Planes(void* sourceTexture, int width, int height, int bitDepth, Plane444Targets& targets);

bool ConvertTo444Planes(
    void* sourceTexture, int bitDepth, int width, int height, bool flipY, const ConvertOptions& options = {}
);

namespace detail {

bool ConvertSemiPlanarToOwnedTargets(
    void* sourceTexture, int bitDepth, ID3D11RenderTargetView* yRtv, ID3D11RenderTargetView* uvRtv,
    ID3D11UnorderedAccessView* yUav, ID3D11UnorderedAccessView* uvUav, int width, int height, bool flipY,
    const ConvertOptions& options
);

bool Convert444ToOwnedTargets(
    void* sourceTexture, int bitDepth, ID3D11RenderTargetView* const planeViews[3], int width, int height, bool flipY,
    const ConvertOptions& options, bool flushForExternal
);

void ReleaseConvertResources();

} // namespace detail

} // namespace record::gpu
