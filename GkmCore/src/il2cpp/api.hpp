#pragma once

#include "il2cpp/types.hpp"

#include <cstddef>
#include <cstdint>

namespace il2cpp {

// clang-format off
#define IL2CPP_EXPORTS(X)                                                                              \
    X(Domain*,     domain_get,             "il2cpp_domain_get",             (),                                           true)  \
    X(Assembly**,  domain_get_assemblies,  "il2cpp_domain_get_assemblies",  (Domain* domain, size_t* count),              true)  \
    X(void,        thread_attach,          "il2cpp_thread_attach",          (Domain* domain),                             true)  \
    X(Image*,      assembly_get_image,     "il2cpp_assembly_get_image",     (Assembly* assembly),                         true)  \
    X(const char*, image_get_name,         "il2cpp_image_get_name",         (Image* image),                               true)  \
    X(Class*,      class_from_name,        "il2cpp_class_from_name",        (Image* image, const char* ns, const char* name), true) \
    X(const char*, class_get_name,         "il2cpp_class_get_name",         (Class* klass),                               true)  \
    X(Class*,      class_get_parent,       "il2cpp_class_get_parent",       (Class* klass),                               true)  \
    X(Type*,       class_get_type,         "il2cpp_class_get_type",         (Class* klass),                               true)  \
    X(Field*,      class_get_fields,       "il2cpp_class_get_fields",       (Class* klass, void** iter),                  true)  \
    X(int32_t,     class_value_size,       "il2cpp_class_value_size",       (Class* klass, uint32_t* align),              false) \
    X(Class*,      class_get_nested_types, "il2cpp_class_get_nested_types", (Class* klass, void** iter),                  true)  \
    X(MethodInfo*, class_get_methods,      "il2cpp_class_get_methods",      (Class* klass, void** iter),                  true)  \
    X(const char*, field_get_name,         "il2cpp_field_get_name",         (Field* field),                               true)  \
    X(int32_t,     field_get_flags,        "il2cpp_field_get_flags",        (Field* field),                               true)  \
    X(int32_t,     field_get_offset,       "il2cpp_field_get_offset",       (Field* field),                               true)  \
    X(const char*, method_get_name,        "il2cpp_method_get_name",        (const MethodInfo* method),                   true)  \
    X(Type*,       method_get_return_type, "il2cpp_method_get_return_type", (const MethodInfo* method),                   true)  \
    X(uint32_t,    method_get_flags,       "il2cpp_method_get_flags",       (const MethodInfo* method, uint32_t* flags),  true)  \
    X(int32_t,     method_get_param_count, "il2cpp_method_get_param_count", (const MethodInfo* method),                   true)  \
    X(Type*,       method_get_param,       "il2cpp_method_get_param",       (const MethodInfo* method, uint32_t index),   true)  \
    X(char*,       type_get_name,          "il2cpp_type_get_name",          (Type* type),                                 true)  \
    X(void*,       type_get_object,        "il2cpp_type_get_object",        (Type* type),                                 true)  \
    X(void,        free_mem,               "il2cpp_free",                   (void* ptr),                                  true)  \
    X(void*,       resolve_icall,          "il2cpp_resolve_icall",          (const char* signature),                      true)  \
    X(void*,       object_new,             "il2cpp_object_new",             (Class* klass),                               false) \
    X(String*,     string_new,             "il2cpp_string_new",             (const char* str),                            true)  \
    X(Array*,      array_new,              "il2cpp_array_new",              (Class* elemClass, size_t length),            false) \
    X(void*,       gchandle_new_weakref,   "il2cpp_gchandle_new_weakref",   (void* obj, bool trackResurrection),          false) \
    X(void*,       gchandle_get_target,    "il2cpp_gchandle_get_target",    (void* gchandle),                             false) \
    X(void,        gchandle_free,          "il2cpp_gchandle_free",          (void* gchandle),                             false)

// NOLINTNEXTLINE(bugprone-macro-parentheses)
#define IL2CPP_DECLARE_EXPORT(ret, name, symbol, params, required) inline ret (*name) params = nullptr;
IL2CPP_EXPORTS(IL2CPP_DECLARE_EXPORT)
#undef IL2CPP_DECLARE_EXPORT
// clang-format on

// Binds GameAssembly exports and attaches the calling thread to the IL2CPP domain.
// Returns false if GameAssembly is null, any required export is missing, or domain is null.
[[nodiscard]] bool Init(void* gameAssembly);

// Native function pointer is the first field of MethodInfo.
[[nodiscard]] inline void* MethodPointer(const MethodInfo* method) {
    return method ? *reinterpret_cast<void* const*>(method) : nullptr;
}

[[nodiscard]] inline void* GetTypeObject(Class* klass) {
    return klass ? type_get_object(class_get_type(klass)) : nullptr;
}

[[nodiscard]] inline bool IsSubclassOf(Class* derived, Class* base) {
    if (!derived || !base) return false;
    for (Class* k = derived; k; k = class_get_parent(k)) {
        if (k == base) return true;
    }
    return false;
}

[[nodiscard]] inline void* NewObject(Class* klass) {
    return (klass && object_new) ? object_new(klass) : nullptr;
}

[[nodiscard]] inline String* NewString(const char* utf8) {
    return (utf8 && string_new) ? string_new(utf8) : nullptr;
}

[[nodiscard]] inline Array* NewArray(Class* elemClass, size_t length) {
    return (elemClass && array_new) ? array_new(elemClass, length) : nullptr;
}

[[nodiscard]] inline void* NewWeakRef(void* obj, bool trackResurrection = false) {
    return (obj && gchandle_new_weakref) ? gchandle_new_weakref(obj, trackResurrection) : nullptr;
}

[[nodiscard]] inline void* GetGCHandleTarget(void* handle) {
    return (handle && gchandle_get_target) ? gchandle_get_target(handle) : nullptr;
}

inline void FreeGCHandle(void* handle) {
    if (handle && gchandle_free) {
        gchandle_free(handle);
    }
}

} // namespace il2cpp
