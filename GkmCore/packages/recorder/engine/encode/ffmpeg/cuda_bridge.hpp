#pragma once

#include <cstdint>

extern "C" {
#include <libavutil/buffer.h>
#include <libavutil/frame.h>
}

namespace record::cuda {

// Matched to the D3D11 adapter by LUID so hybrid-graphics setups fail cleanly.
bool InitializeFor(void* d3d11Device);
bool Available();
bool PreferredAdapterLuid(char out[8]);
AVBufferRef* DeviceRef();

// CUDA context is thread-local; wrap any frame copy or send_frame with Push/Pop.
void PushContext();
void PopContext();

class PlaneCopier {
public:
    static PlaneCopier*
    Create(void* yTexture, void* uTexture, void* vTexture, int width, int height, int bytesPerSample);
    ~PlaneCopier();

    PlaneCopier(const PlaneCopier&) = delete;
    PlaneCopier& operator=(const PlaneCopier&) = delete;

    bool CopyTo(AVFrame* frame) const;

private:
    PlaneCopier() = default;

    void* resources_[3] = {nullptr, nullptr, nullptr};
    int width_ = 0;
    int height_ = 0;
    int bytesPerSample_ = 1;
};

} // namespace record::cuda
