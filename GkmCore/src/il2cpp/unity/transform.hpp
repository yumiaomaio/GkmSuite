#pragma once

#include "il2cpp/unity/classes.hpp"
#include "il2cpp/unity/object.hpp"
#include "il2cpp/unity/types.hpp"

#include <initializer_list>
#include <string_view>

namespace unity {
namespace detail {

using ObjectGetter_t = void* (*)(void* self, const MethodInfo* method);
using TransformGetChildCount_t = int (*)(void* self, const MethodInfo* method);
using TransformGetChild_t = void* (*)(void* self, int index, const MethodInfo* method);
using TransformSetParent_t = void (*)(void* self, void* parent, bool worldPositionStays, const MethodInfo* method);
using TransformGetSiblingIndex_t = int (*)(void* self, const MethodInfo* method);
using TransformSetSiblingIndex_t = void (*)(void* self, int index, const MethodInfo* method);
using TransformScaleInjected_t = void (*)(void* nativeTransform, Vector3* value, const MethodInfo* method);

inline il2cpp::AutoMethod<ObjectGetter_t> componentGetGameObject{&classes::Component, "get_gameObject", 0};
inline il2cpp::AutoMethod<ObjectGetter_t> componentGetTransform{&classes::Component, "get_transform", 0};
inline il2cpp::AutoMethod<ObjectGetter_t> gameObjectGetTransform{&classes::GameObject, "get_transform", 0};
inline il2cpp::AutoMethod<ObjectGetter_t> transformGetParent{&classes::Transform, "get_parent", 0};
inline il2cpp::AutoMethod<TransformSetParent_t> transformSetParent{
    &classes::Transform, "SetParent", {"UnityEngine.Transform", "System.Boolean"}
};
inline il2cpp::AutoMethod<TransformGetSiblingIndex_t> transformGetSiblingIndex{
    &classes::Transform, "GetSiblingIndex", 0
};
inline il2cpp::AutoMethod<TransformSetSiblingIndex_t> transformSetSiblingIndex{
    &classes::Transform, "SetSiblingIndex", {"System.Int32"}
};
inline il2cpp::AutoMethod<TransformScaleInjected_t> transformGetLocalScale{
    &classes::Transform, "get_localScale_Injected", {"System.IntPtr", "UnityEngine.Vector3&"}
};
inline il2cpp::AutoMethod<TransformScaleInjected_t> transformSetLocalScale{
    &classes::Transform, "set_localScale_Injected", {"System.IntPtr", "UnityEngine.Vector3&"}
};
inline il2cpp::AutoMethod<TransformGetChildCount_t> transformGetChildCount{&classes::Transform, "get_childCount", 0};
inline il2cpp::AutoMethod<TransformGetChild_t> transformGetChild{&classes::Transform, "GetChild", {"System.Int32"}};

} // namespace detail

inline void* GetGameObject(void* component) {
    return component ? detail::componentGetGameObject(component, nullptr) : nullptr;
}

inline void* GetComponentTransform(void* component) {
    return component ? detail::componentGetTransform(component, nullptr) : nullptr;
}

inline void* GetGameObjectTransform(void* gameObject) {
    return gameObject ? detail::gameObjectGetTransform(gameObject, nullptr) : nullptr;
}

inline void* GetParent(void* transform) {
    return transform ? detail::transformGetParent(transform, nullptr) : nullptr;
}

inline void SetParent(void* transform, void* parent, bool worldPositionStays = false) {
    if (transform) {
        detail::transformSetParent(transform, parent, worldPositionStays, nullptr);
    }
}

inline int GetSiblingIndex(void* transform) {
    return transform ? detail::transformGetSiblingIndex(transform, nullptr) : 0;
}

inline void SetSiblingIndex(void* transform, int index) {
    if (transform) {
        detail::transformSetSiblingIndex(transform, index, nullptr);
    }
}

inline Vector3 GetLocalScale(void* nativeTransform) {
    Vector3 scale{1.0f, 1.0f, 1.0f};
    if (nativeTransform) {
        detail::transformGetLocalScale(nativeTransform, &scale, nullptr);
    }
    return scale;
}

inline void SetLocalScale(void* nativeTransform, Vector3* value) {
    if (nativeTransform && value) {
        detail::transformSetLocalScale(nativeTransform, value, nullptr);
    }
}

inline int GetChildCount(void* transform) {
    return transform ? detail::transformGetChildCount(transform, nullptr) : 0;
}

inline void* GetChild(void* transform, int index) {
    return transform ? detail::transformGetChild(transform, index, nullptr) : nullptr;
}

inline void* FindChild(void* parent, std::wstring_view name) {
    const int count = GetChildCount(parent);
    for (int i = 0; i < count; ++i) {
        void* child = GetChild(parent, i);
        if (child && GetName(child) == name) return child;
    }
    return nullptr;
}

inline void* FindDescendant(void* root, std::initializer_list<std::wstring_view> path) {
    void* current = root;
    for (std::wstring_view segment : path) {
        current = FindChild(current, segment);
        if (!current) return nullptr;
    }
    return current;
}

} // namespace unity
