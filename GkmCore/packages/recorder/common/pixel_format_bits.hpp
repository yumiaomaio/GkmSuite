#pragma once

#include <cstdint>
#include <string_view>

namespace record {

enum PixelFormatBits : std::uint32_t {
    kPixelFormat420p = 1u << 0,
    kPixelFormat422p = 1u << 1,
    kPixelFormat444p = 1u << 2,
    kPixelFormat420p10 = 1u << 3,
    kPixelFormat422p10 = 1u << 4,
    kPixelFormat444p10 = 1u << 5,
};

inline constexpr std::uint32_t kPixelFormatChroma444 = kPixelFormat444p | kPixelFormat444p10;
inline constexpr std::uint32_t kPixelFormatChroma422 = kPixelFormat422p | kPixelFormat422p10;
inline constexpr std::uint32_t kPixelFormatDepth10 = kPixelFormat420p10 | kPixelFormat422p10 | kPixelFormat444p10;

// Canonical pixel-format ID to capability bit mapping shared by control, engine, and frontend.
constexpr std::uint32_t PixelFormatBitForName(std::string_view name) {
    if (name == "yuv420p") return kPixelFormat420p;
    if (name == "yuv422p") return kPixelFormat422p;
    if (name == "yuv444p") return kPixelFormat444p;
    if (name == "yuv420p10le") return kPixelFormat420p10;
    if (name == "yuv422p10le") return kPixelFormat422p10;
    if (name == "yuv444p10le") return kPixelFormat444p10;
    return 0;
}

} // namespace record
