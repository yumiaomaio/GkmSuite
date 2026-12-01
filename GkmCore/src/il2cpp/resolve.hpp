#pragma once

#include "il2cpp/api.hpp"

#include <cstdint>
#include <optional>
#include <string_view>

namespace il2cpp {

struct ResolveReport {
    int errors = 0;
    int warnings = 0;
};

using ResolveFailHandler = void (*)(const char* name);

void SetResolveFailHandler(ResolveFailHandler handler);
[[nodiscard]] ResolveReport ResolveAll();

[[nodiscard]] Image* FindImage(std::string_view assembly);
[[nodiscard]] Class* FindClass(std::string_view name, std::string_view ns, std::string_view assembly);
[[nodiscard]] Class* FindNestedClass(Class* outer, std::string_view name);
[[nodiscard]] Field* FindField(Class* klass, std::string_view name);
[[nodiscard]] std::optional<int32_t> FindFieldOffset(Class* klass, std::string_view name);

[[nodiscard]] bool TypeNameMatches(Type* type, std::string_view want);
[[nodiscard]] bool MethodReturns(const MethodInfo* method, std::string_view typeName);
[[nodiscard]] bool MethodParamMatches(const MethodInfo* method, uint32_t index, std::string_view typeName);

template <typename Pred> [[nodiscard]] MethodInfo* FindMethod(Class* klass, Pred&& pred) {
    if (!klass) return nullptr;
    void* iter = nullptr;
    while (MethodInfo* method = class_get_methods(klass, &iter)) {
        if (pred(method)) return method;
    }
    return nullptr;
}

template <typename Pred> [[nodiscard]] MethodInfo* FindNestedMethod(Class* klass, Pred&& pred) {
    if (!klass) return nullptr;
    void* niter = nullptr;
    while (Class* nested = class_get_nested_types(klass, &niter)) {
        if (MethodInfo* method = FindMethod(nested, pred)) return method;
    }
    return nullptr;
}

} // namespace il2cpp
