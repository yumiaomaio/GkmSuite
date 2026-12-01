#pragma once

namespace record::gpu {

bool ScaleImage(
    void* sourceTexture, int srcWidth, int srcHeight, int dstWidth, int dstHeight, void** outTexture,
    bool highPrecisionSdr = false
);

} // namespace record::gpu
