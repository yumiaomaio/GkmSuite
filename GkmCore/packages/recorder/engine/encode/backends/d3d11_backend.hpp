#pragma once

#include "recorder/engine/session.hpp"
#include "recorder/engine/encode/policy/color_metadata.hpp"
#include "recorder/engine/encode/policy/format_policy.hpp"

#include <d3d11.h>
#include <wrl/client.h>

#include <string>
#include <unordered_map>

extern "C" {
#include <libavutil/buffer.h>
#include <libavutil/dict.h>
}

namespace record::encode {

struct EncodeSession;

struct PlaneViews {
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> y;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> uv;
};

struct TextureSliceKey {
    ID3D11Texture2D* texture = nullptr;
    intptr_t slice = 0;

    bool operator==(const TextureSliceKey& other) const noexcept {
        return texture == other.texture && slice == other.slice;
    }
};

struct TextureSliceKeyHash {
    size_t operator()(const TextureSliceKey& k) const noexcept {
        const size_t h1 = std::hash<ID3D11Texture2D*>{}(k.texture);
        const size_t h2 = std::hash<intptr_t>{}(k.slice);
        return h1 ^ (h2 + 0x9e3779b97f4a7c15ULL + (h1 << 6) + (h1 >> 2));
    }
};

struct D3d11State {
    Microsoft::WRL::ComPtr<ID3D11Device> device;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
    AVBufferRef* deviceRef = nullptr;
    AVBufferRef* framesRef = nullptr;
    std::unordered_map<TextureSliceKey, PlaneViews, TextureSliceKeyHash> planeCache;

    ~D3d11State();
};

bool StartD3d11Session(
    EncodeSession& session, Microsoft::WRL::ComPtr<ID3D11Device> device,
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> deviceContext, const ResolvedEncoderConfig& resolved,
    const std::wstring& path, const EncoderSettings& settings, int fps, const ColorProfile& color,
    AVDictionary** codecOptions, int32_t* statusOut
);

bool AppendD3d11Texture(EncodeSession& session, void* sourceTexture, int64_t timestampNs);

} // namespace record::encode
