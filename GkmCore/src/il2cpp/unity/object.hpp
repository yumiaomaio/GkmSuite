#pragma once

#include "il2cpp/api.hpp"
#include "il2cpp/types.hpp"
#include "il2cpp/unity/classes.hpp"
#include "il2cpp/unity/types.hpp"

#include <cstdint>
#include <string_view>
#include <vector>

namespace unity {
namespace detail {

using ObjectGetName_t = void* (*)(void* self, const MethodInfo* method);
using ObjectGetInstanceId_t = int32_t (*)(void* self, const MethodInfo* method);
using ObjectSetName_t = void (*)(void* obj, il2cpp::String* value, const MethodInfo* method);
using ObjectInstantiate_t = void* (*)(void* original, const MethodInfo* method);
using GameObjectCtorName_t = void (*)(void* self, il2cpp::String* name, const MethodInfo* method);
using GameObjectAddComponent_t = void* (*)(void* self, void* typeObj, const MethodInfo* method);
using GameObjectGetComponent_t = void* (*)(void* self, void* typeObj, const MethodInfo* method);
using FindObjectsOfType_t = void* (*)(void* typeObj, const MethodInfo* method);
using FindObjectsOfTypeAll_t = void* (*)(void* typeObj, bool includeInactive, const MethodInfo* method);
using FindFirstObjectByType_t = void* (*)(void* typeObj, int findObjectsInactive, const MethodInfo* method);
using GameObjectSetActive_t = void (*)(void* self, bool active, const MethodInfo* method);
using GetComponentInParent_t = void* (*)(void* self, void* typeObj, bool includeInactive, const MethodInfo* method);

inline il2cpp::AutoMethod<ObjectGetName_t> objectGetName{&classes::Object, "get_name"};
inline il2cpp::AutoMethod<ObjectGetInstanceId_t> objectGetInstanceId{&classes::Object, "GetInstanceID"};
inline il2cpp::AutoMethod<ObjectSetName_t> objectSetName{&classes::Object, "set_name", {"System.String"}};
inline il2cpp::AutoMethod<ObjectInstantiate_t> objectInstantiate{
    &classes::Object, "Instantiate", {"UnityEngine.Object"}
};
inline il2cpp::AutoMethod<GameObjectCtorName_t> gameObjectCtorName{
    &classes::GameObject, ".ctor", {"System.String"}
};
inline il2cpp::AutoMethod<GameObjectAddComponent_t> gameObjectAddComponent{
    &classes::GameObject, "AddComponent", {"System.Type"}
};
inline il2cpp::AutoMethod<GameObjectGetComponent_t> gameObjectGetComponent{
    &classes::GameObject, "GetComponent", {"System.Type"}
};
inline il2cpp::AutoMethod<FindObjectsOfType_t> findObjectsOfType{
    &classes::Object, "FindObjectsOfType", {"System.Type"}
};
inline il2cpp::AutoMethod<FindObjectsOfTypeAll_t> findObjectsOfTypeAll{
    &classes::Object, "FindObjectsOfType", {"System.Type", "System.Boolean"}
};
inline il2cpp::AutoMethod<FindFirstObjectByType_t> findFirstObjectByType{
    &classes::Object, "FindFirstObjectByType", {"System.Type", "UnityEngine.FindObjectsInactive"}
};
inline il2cpp::AutoMethod<GameObjectSetActive_t> gameObjectSetActive{
    &classes::GameObject, "SetActive", {"System.Boolean"}
};
inline il2cpp::AutoMethod<GetComponentInParent_t> componentGetComponentInParent{
    &classes::Component, "GetComponentInParent", {"System.Type", "System.Boolean"}
};

} // namespace detail

template <typename ObjT = void>
std::vector<ObjT*> FindAllObjects(const il2cpp::AutoClass* cls, bool includeInactive = false) {
    if (!cls || !cls->klass) return {};

    void* typeObj = il2cpp::GetTypeObject(cls->klass);
    if (!typeObj) return {};
    void* array = includeInactive ? detail::findObjectsOfTypeAll(typeObj, true, nullptr)
                                  : detail::findObjectsOfType(typeObj, nullptr);
    auto span = il2cpp::GetArraySpan<void*>(array);
    if (span.empty()) return {};

    std::vector<ObjT*> result;
    result.reserve(span.size());
    for (void* elem : span) {
        result.emplace_back(static_cast<ObjT*>(elem));
    }
    return result;
}

// FindObjectsInactive.Include = 1
template <typename ObjT = void> ObjT* FindFirstObject(const il2cpp::AutoClass* cls) {
    if (!cls || !cls->klass) return nullptr;

    void* typeObj = il2cpp::GetTypeObject(cls->klass);
    if (!typeObj) return nullptr;
    return static_cast<ObjT*>(detail::findFirstObjectByType(typeObj, 1, nullptr));
}

inline std::wstring_view GetName(void* obj) {
    if (!obj) return {};
    return il2cpp::ManagedStringView(detail::objectGetName(obj, nullptr));
}

inline int32_t GetInstanceId(void* obj) {
    return obj ? detail::objectGetInstanceId(obj, nullptr) : 0;
}

inline void SetName(void* obj, const char* nameUtf8) {
    if (!obj || !nameUtf8) return;
    if (il2cpp::String* managed = il2cpp::NewString(nameUtf8)) {
        detail::objectSetName(obj, managed, nullptr);
    }
}

inline void* Instantiate(void* original) {
    return original ? detail::objectInstantiate(original, nullptr) : nullptr;
}

inline void* CreateGameObject(const char* nameUtf8) {
    if (!classes::GameObject.klass) return nullptr;
    void* go = il2cpp::NewObject(classes::GameObject.klass);
    if (!go) return nullptr;
    detail::gameObjectCtorName(go, il2cpp::NewString(nameUtf8 ? nameUtf8 : ""), nullptr);
    return go;
}

inline void* AddComponent(void* gameObject, const il2cpp::AutoClass* cls) {
    if (!gameObject || !cls || !cls->klass) return nullptr;
    void* typeObj = il2cpp::GetTypeObject(cls->klass);
    if (!typeObj) return nullptr;
    return detail::gameObjectAddComponent(gameObject, typeObj, nullptr);
}

template <typename ComponentT = void>
ComponentT* GetComponent(void* gameObject, const il2cpp::AutoClass* cls) {
    if (!gameObject || !cls || !cls->klass) return nullptr;
    void* typeObj = il2cpp::GetTypeObject(cls->klass);
    if (!typeObj) return nullptr;
    return static_cast<ComponentT*>(detail::gameObjectGetComponent(gameObject, typeObj, nullptr));
}

inline void SetGameObjectActive(void* gameObject, bool active) {
    if (gameObject) {
        detail::gameObjectSetActive(gameObject, active, nullptr);
    }
}

template <typename ComponentT = void>
ComponentT* GetComponentInParent(void* component, const il2cpp::AutoClass* cls, bool includeInactive = true) {
    if (!component || !cls || !cls->klass) return nullptr;
    void* typeObj = il2cpp::GetTypeObject(cls->klass);
    if (!typeObj) return nullptr;
    return static_cast<ComponentT*>(
        detail::componentGetComponentInParent(component, typeObj, includeInactive, nullptr)
    );
}

inline bool IsInstanceOf(const void* obj, const il2cpp::AutoClass* cls) {
    if (!obj || !cls) return false;
    return il2cpp::IsSubclassOf(il2cpp::ObjectClass(obj), cls->klass);
}

} // namespace unity
