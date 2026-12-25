#pragma once

#include <cstddef>

namespace unity {

struct Vector2 {
    float x;
    float y;
};

struct Vector3 {
    float x;
    float y;
    float z;
};

struct Rect {
    float x;
    float y;
    float width;
    float height;
};

struct Color {
    float r;
    float g;
    float b;
    float a;
};

// UnityEngine.Object stores its native C++ counterpart pointer (m_CachedPtr) at offset 0x10.
template <typename NativeT = void> NativeT* GetNativePtr(const void* obj) {
    if (!obj) return nullptr;
    return *reinterpret_cast<NativeT* const*>(static_cast<const std::byte*>(obj) + 0x10);
}

} // namespace unity
