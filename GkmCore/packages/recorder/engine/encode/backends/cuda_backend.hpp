#pragma once

#include "recorder/engine/session.hpp"
#include "recorder/engine/encode/policy/color_metadata.hpp"
#include "recorder/engine/encode/policy/format_policy.hpp"

#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <cstdint>
#include <memory>
#include <string>

extern "C" {
#include <libavutil/buffer.h>
#include <libavutil/dict.h>
}

namespace record::cuda {
class PlaneCopier;
} // namespace record::cuda

namespace record::encode {

struct EncodeSession;

struct Cuda444State {
    Microsoft::WRL::ComPtr<ID3D11Device> device;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
    AVBufferRef* framesRef = nullptr;
    std::unique_ptr<cuda::PlaneCopier> copier;

    ~Cuda444State();
};

bool StartCuda444Session(
    EncodeSession& session, ID3D11Device* device, ID3D11DeviceContext* context, const ResolvedEncoderConfig& resolved,
    const std::wstring& path, const EncoderSettings& settings, int fps, const ColorProfile& color,
    AVDictionary** codecOptions, void* sourceTexture, int32_t* statusOut
);

bool AppendCudaTexture(EncodeSession& session, void* sourceTexture, int64_t timestampNs);

} // namespace record::encode
