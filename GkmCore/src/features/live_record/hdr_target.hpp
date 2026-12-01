#pragma once

#include <cstdint>

namespace LiveRecord::HdrTarget {

struct Snapshot {
    void* renderTexture = nullptr;
    void* nativeTexture = nullptr;
    int width = 0;
    int height = 0;
    uint64_t frameCount = 0;
};

void SetRequested(bool requested);
bool IsRequested();
bool TryGetTarget(Snapshot& out);

}  // namespace LiveRecord::HdrTarget
