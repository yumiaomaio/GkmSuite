#pragma once

#include "il2cpp/types.hpp"

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>

namespace il2cpp {

namespace detail {

struct ClassSpec {
    Class** out;
    const char* name;
    const char* ns;
    const char* assembly;
    const char* outer = nullptr;
};

struct MethodSpec {
    void** out;
    Class* const* klassSlot;
    const char* methodName;
    int exactArgCount = -1;
    std::span<const char* const> argTypes{};
    uint32_t requiredFlags = 0;
};

void RegisterClassEntry(const ClassSpec& spec);
void RegisterField(int32_t* out, Class* const* klassSlot, const char* fieldName);
void RegisterMethod(const MethodSpec& spec);
void RegisterIcall(void** out, const char* signature);
void ReportUnresolved(const char* label);

template <typename T>
[[nodiscard]] T* FieldPtr(void* obj, int32_t offset) {
    if (!obj || offset < 0) return nullptr;
    return reinterpret_cast<T*>(static_cast<std::byte*>(obj) + offset);
}

template <typename T>
[[nodiscard]] T FieldRead(void* obj, int32_t offset) {
    if (auto* p = FieldPtr<T>(obj, offset)) return *p;
    return T{};
}

template <typename T>
void FieldWrite(void* obj, int32_t offset, T value) {
    if (auto* p = FieldPtr<T>(obj, offset)) *p = value;
}

template <typename ObjT>
[[nodiscard]] ObjT* FieldRef(void* obj, int32_t offset) {
    if (auto* p = FieldPtr<ObjT*>(obj, offset)) return *p;
    return nullptr;
}

template <typename Fn, typename... Args>
decltype(auto) InvokeResolved(void* fn, const char* label, bool& alerted, Args&&... args) {
    auto typed = reinterpret_cast<Fn>(fn);
    using Ret = decltype(typed(std::forward<Args>(args)...));
    if (!fn) {
        if (!alerted) {
            alerted = true;
            ReportUnresolved(label);
        }
        if constexpr (std::is_void_v<Ret>) return;
        else if constexpr (std::is_pointer_v<Ret>) return static_cast<Ret>(nullptr);
        else return Ret{};
    }
    if constexpr (std::is_void_v<Ret>) {
        typed(std::forward<Args>(args)...);
    } else {
        return typed(std::forward<Args>(args)...);
    }
}

} // namespace detail

// ==================== Static Metadata Handles ====================
// All Auto* objects must have static storage duration (resolver writes into their slots).

class AutoClass {
public:
    Class* klass = nullptr;

    AutoClass(
        const char* name, const char* ns, const char* assembly,
        const char* outer = nullptr
    ) {
        assert(name && *name);
        assert(ns != nullptr);
        assert(assembly && *assembly);
        detail::RegisterClassEntry({
            .out      = &klass,
            .name     = name,
            .ns       = ns,
            .assembly = assembly,
            .outer    = outer,
        });
    }

    AutoClass(const AutoClass&) = delete;
    AutoClass& operator=(const AutoClass&) = delete;
    AutoClass(AutoClass&&) = delete;
    AutoClass& operator=(AutoClass&&) = delete;

    explicit operator bool() const { return klass != nullptr; }
    operator Class*() const { return klass; }
};

class AutoField {
public:
    int32_t offset = -1;

    AutoField(const AutoClass* cls, const char* fieldName) {
        assert(cls && fieldName && *fieldName);
        detail::RegisterField(&offset, &cls->klass, fieldName);
    }

    AutoField(const AutoField&) = delete;
    AutoField& operator=(const AutoField&) = delete;
    AutoField(AutoField&&) = delete;
    AutoField& operator=(AutoField&&) = delete;

    template <typename T>
    [[nodiscard]] T* Ptr(void* obj) const { return detail::FieldPtr<T>(obj, offset); }

    template <typename T>
    [[nodiscard]] T Read(void* obj) const { return detail::FieldRead<T>(obj, offset); }

    template <typename T>
    void Write(void* obj, T value) const { detail::FieldWrite<T>(obj, offset, value); }

    template <typename ObjT = void>
    [[nodiscard]] ObjT* Ref(void* obj) const { return detail::FieldRef<ObjT>(obj, offset); }

    explicit operator bool() const { return offset >= 0; }
};

// Resolves lazily along the runtime base-class chain for inflated generic types.
class DynamicField {
public:
    explicit DynamicField(const char* fieldName) : name_(fieldName) {
        assert(fieldName && *fieldName);
    }

    DynamicField(const DynamicField&) = delete;
    DynamicField& operator=(const DynamicField&) = delete;
    DynamicField(DynamicField&&) = delete;
    DynamicField& operator=(DynamicField&&) = delete;

    std::optional<int32_t> Resolve(void* objOrKlass, bool isInstance = true);

    template <typename T>
    [[nodiscard]] T* Ptr(void* obj) {
        EnsureResolved(obj);
        return detail::FieldPtr<T>(obj, offset_);
    }

    template <typename T>
    [[nodiscard]] T Read(void* obj) {
        EnsureResolved(obj);
        return detail::FieldRead<T>(obj, offset_);
    }

    template <typename T>
    void Write(void* obj, T value) {
        EnsureResolved(obj);
        detail::FieldWrite<T>(obj, offset_, value);
    }

    template <typename ObjT = void>
    [[nodiscard]] ObjT* Ref(void* obj) {
        EnsureResolved(obj);
        return detail::FieldRef<ObjT>(obj, offset_);
    }

    [[nodiscard]] const char* Name() const { return name_; }
    [[nodiscard]] std::optional<int32_t> Offset() const {
        return offset_ >= 0 ? std::optional<int32_t>{offset_} : std::nullopt;
    }
    [[nodiscard]] bool IsResolved() const { return offset_ >= 0; }
    explicit operator bool() const { return offset_ >= 0; }

private:
    void EnsureResolved(void* obj) {
        if (offset_ < 0 && !attempted_) {
            Resolve(obj);
        }
    }

    const char* name_;
    int32_t offset_ = -1;
    bool attempted_ = false;
};

// Match precedence: argTypes (""/"*" = wildcard) > exactArgCount > first-by-name.
template <typename Fn>
class AutoMethod {
public:
    void* fn = nullptr;

    AutoMethod(
        const AutoClass* cls, const char* methodName, int exactArgCount = -1,
        uint32_t requiredFlags = 0
    ) : name_(methodName) {
        assert(cls && methodName && *methodName);
        detail::RegisterMethod({
            .out           = &fn,
            .klassSlot     = &cls->klass,
            .methodName    = methodName,
            .exactArgCount = exactArgCount,
            .requiredFlags = requiredFlags,
        });
    }

    AutoMethod(
        const AutoClass* cls, const char* methodName,
        std::initializer_list<const char*> argTypes, uint32_t requiredFlags = 0
    ) : name_(methodName) {
        assert(cls && methodName && *methodName);
        detail::RegisterMethod({
            .out           = &fn,
            .klassSlot     = &cls->klass,
            .methodName    = methodName,
            .argTypes      = {argTypes.begin(), argTypes.size()},
            .requiredFlags = requiredFlags,
        });
    }

    AutoMethod(const AutoMethod&) = delete;
    AutoMethod& operator=(const AutoMethod&) = delete;
    AutoMethod(AutoMethod&&) = delete;
    AutoMethod& operator=(AutoMethod&&) = delete;

    [[nodiscard]] Fn Ptr() const { return reinterpret_cast<Fn>(fn); }

    template <typename... Args>
    decltype(auto) operator()(Args&&... args) const {
        return detail::InvokeResolved<Fn>(fn, name_, alerted_, std::forward<Args>(args)...);
    }

    explicit operator bool() const { return fn != nullptr; }

private:
    const char* name_;
    mutable bool alerted_ = false;
};

template <typename Fn = void*>
class AutoIcall {
public:
    void* fn = nullptr;

    explicit AutoIcall(const char* signature) : signature_(signature) {
        assert(signature && *signature);
        detail::RegisterIcall(&fn, signature);
    }

    AutoIcall(const AutoIcall&) = delete;
    AutoIcall& operator=(const AutoIcall&) = delete;
    AutoIcall(AutoIcall&&) = delete;
    AutoIcall& operator=(AutoIcall&&) = delete;

    [[nodiscard]] Fn Ptr() const { return reinterpret_cast<Fn>(fn); }

    template <typename... Args>
    decltype(auto) operator()(Args&&... args) const {
        return detail::InvokeResolved<Fn>(fn, signature_, alerted_, std::forward<Args>(args)...);
    }

    explicit operator bool() const { return fn != nullptr; }

private:
    const char* signature_;
    mutable bool alerted_ = false;
};

} // namespace il2cpp
