#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

// Opaque IL2CPP runtime method descriptor (used directly in hook signatures).
struct MethodInfo;

namespace il2cpp {

struct Domain;
struct Assembly;
struct Image;
struct Class;
struct Field;
struct Type;

// ECMA-335 MethodAttributes.Static / FieldAttributes.Static
inline constexpr uint32_t kStaticFlag = 0x0010;

struct Object {
    Class* klass;
    void* monitor;
};

struct String : Object {
    int32_t length;
    wchar_t chars[1];
};

struct Array : Object {
    void* bounds;
    uintptr_t maxLength;
};

struct List : Object {
    Array* items;
    int32_t size;
    int32_t version;
};

static_assert(sizeof(Object) == 0x10);
static_assert(offsetof(String, length) == 0x10);
static_assert(offsetof(String, chars) == 0x14);
static_assert(sizeof(Array) == 0x20);
static_assert(sizeof(List) == 0x20);

[[nodiscard]] inline Class* ObjectClass(const void* obj) {
    return obj ? static_cast<const Object*>(obj)->klass : nullptr;
}

[[nodiscard]] inline std::wstring_view ManagedStringView(const void* str) {
    if (!str) return {};
    const auto* s = static_cast<const String*>(str);
    if (s->length <= 0 || s->length >= (1 << 24)) return {};
    return {s->chars, static_cast<size_t>(s->length)};
}

[[nodiscard]] inline int GetArrayLength(const void* array) {
    if (!array) return -1;
    const auto* a = static_cast<const Array*>(array);
    if (a->maxLength > (1u << 20)) return -1; // wild-pointer guard
    return static_cast<int>(a->maxLength);
}

template <typename T> [[nodiscard]] std::span<T> GetArraySpan(void* array) {
    const int len = GetArrayLength(array);
    if (len <= 0) return {};
    auto* data = reinterpret_cast<T*>(static_cast<std::byte*>(array) + sizeof(Array));
    return {data, static_cast<size_t>(len)};
}

template <typename T> [[nodiscard]] std::span<const T> GetArraySpan(const void* array) {
    const int len = GetArrayLength(array);
    if (len <= 0) return {};
    const auto* data = reinterpret_cast<const T*>(static_cast<const std::byte*>(array) + sizeof(Array));
    return {data, static_cast<size_t>(len)};
}

[[nodiscard]] inline void* GetObjectArrayAt(void* array, int index) {
    const auto span = GetArraySpan<void*>(array);
    if (index < 0 || static_cast<size_t>(index) >= span.size()) return nullptr;
    return span[static_cast<size_t>(index)];
}

[[nodiscard]] inline int GetListLength(const void* list) {
    if (!list) return -1;
    const auto* l = static_cast<const List*>(list);
    if (l->size < 0 || l->size > (1 << 20)) return -1; // wild-pointer guard
    return l->size;
}

[[nodiscard]] inline void* GetListAt(void* list, int index) {
    const int len = GetListLength(list);
    if (index < 0 || index >= len) return nullptr;
    return GetObjectArrayAt(static_cast<List*>(list)->items, index);
}

} // namespace il2cpp
