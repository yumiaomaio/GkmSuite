#pragma once

#include "il2cpp/unity/classes.hpp"
#include "il2cpp/unity/types.hpp"

namespace unity {
namespace detail {

using RectGetRectInjected_t = void (*)(void* nativeRectTransform, Rect* outRect, const MethodInfo* method);
using RectGetVector2Injected_t = void (*)(void* nativeRectTransform, Vector2* outValue, const MethodInfo* method);
using RectSetVector2_t = void (*)(void* rectTransform, Vector2 value, const MethodInfo* method);

inline il2cpp::AutoMethod<RectGetRectInjected_t> rectGetRectInjected{
    &classes::RectTransform, "get_rect_Injected", {"System.IntPtr", "UnityEngine.Rect&"}
};
inline il2cpp::AutoMethod<RectGetVector2Injected_t> rectGetSizeDeltaInjected{
    &classes::RectTransform, "get_sizeDelta_Injected", {"System.IntPtr", "UnityEngine.Vector2&"}
};
inline il2cpp::AutoMethod<RectSetVector2_t> rectSetSizeDelta{
    &classes::RectTransform, "set_sizeDelta", {"UnityEngine.Vector2"}
};
inline il2cpp::AutoMethod<RectGetVector2Injected_t> rectGetAnchoredPosInjected{
    &classes::RectTransform, "get_anchoredPosition_Injected", {"System.IntPtr", "UnityEngine.Vector2&"}
};
inline il2cpp::AutoMethod<RectSetVector2_t> rectSetAnchoredPos{
    &classes::RectTransform, "set_anchoredPosition", {"UnityEngine.Vector2"}
};
inline il2cpp::AutoMethod<RectSetVector2_t> rectSetAnchorMin{
    &classes::RectTransform, "set_anchorMin", {"UnityEngine.Vector2"}
};
inline il2cpp::AutoMethod<RectSetVector2_t> rectSetAnchorMax{
    &classes::RectTransform, "set_anchorMax", {"UnityEngine.Vector2"}
};
inline il2cpp::AutoMethod<RectSetVector2_t> rectSetPivot{
    &classes::RectTransform, "set_pivot", {"UnityEngine.Vector2"}
};

} // namespace detail

inline Rect GetRect(void* rectTransform) {
    Rect rect{};
    if (void* native = GetNativePtr(rectTransform)) {
        detail::rectGetRectInjected(native, &rect, nullptr);
    }
    return rect;
}

inline Vector2 GetSizeDelta(void* rectTransform) {
    Vector2 value{};
    if (void* native = GetNativePtr(rectTransform)) {
        detail::rectGetSizeDeltaInjected(native, &value, nullptr);
    }
    return value;
}

inline void SetSizeDelta(void* rectTransform, Vector2 value) {
    if (GetNativePtr(rectTransform)) {
        detail::rectSetSizeDelta(rectTransform, value, nullptr);
    }
}

inline Vector2 GetAnchoredPosition(void* rectTransform) {
    Vector2 value{};
    if (void* native = GetNativePtr(rectTransform)) {
        detail::rectGetAnchoredPosInjected(native, &value, nullptr);
    }
    return value;
}

inline void SetAnchoredPosition(void* rectTransform, Vector2 value) {
    if (GetNativePtr(rectTransform)) {
        detail::rectSetAnchoredPos(rectTransform, value, nullptr);
    }
}

inline void SetAnchorMin(void* rectTransform, Vector2 value) {
    if (GetNativePtr(rectTransform)) {
        detail::rectSetAnchorMin(rectTransform, value, nullptr);
    }
}

inline void SetAnchorMax(void* rectTransform, Vector2 value) {
    if (GetNativePtr(rectTransform)) {
        detail::rectSetAnchorMax(rectTransform, value, nullptr);
    }
}

inline void SetPivot(void* rectTransform, Vector2 value) {
    if (GetNativePtr(rectTransform)) {
        detail::rectSetPivot(rectTransform, value, nullptr);
    }
}

} // namespace unity
