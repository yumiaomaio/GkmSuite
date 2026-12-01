#pragma once

#include "recorder/engine/session.hpp"

#include <cstdint>
#include <string>

namespace record::encode {

bool StartHardwareSession(const StartParams& params, int32_t* statusOut);
bool StartSoftwareSession(const StartParams& params, int inputFormat, int32_t* statusOut);
bool ResolveSoftwareOutputSize(const StartParams& params, int& outWidth, int& outHeight);

bool AppendTexture(void* sourceTexture, int64_t timestampNs);
bool AppendRgba(const uint8_t* pixels, int width, int height, int rowPitch, int64_t timestampNs, bool topDown = false);

bool AppendSemiPlanar(
    const uint8_t* pixels, int width, int height, int bitDepth, int64_t timestampNs, bool topDown = false
);

bool AppendYuv444(
    const uint8_t* pixels, int width, int height, int bitDepth, int64_t timestampNs, bool topDown = false
);

bool StopSession();
std::string ActivePixelFormatName();

} // namespace record::encode
