/**
 * @file resolve.cpp
 * @brief Assembly image indexing, deduplicated batch metadata resolution, and runtime queries.
 *
 * Key Mechanisms:
 * - Assembly Image Index: Caches assembly names (stripped of ".dll") to Image* for O(1) lookup.
 * - Hash-Deduped Batch Resolution: Resolves classes, fields, methods, and icalls in 4 passes
 *   with per-pass caches so duplicate registrations share one IL2CPP query, then releases queues.
 * - Error vs Warning Separation: Missing metadata increments errors; ambiguous arity matches
 *   still bind the first overload and record warnings without triggering outdated-hook alerts.
 * - Lazy DynamicField Resolution: Walks the runtime parent chain once and caches failure state.
 */

#include "il2cpp/resolve.hpp"
#include "il2cpp/registry.hpp"

#include "core/util/log.hpp"

#include <atomic>
#include <format>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace il2cpp {
namespace {

// ==================== Constants & Types ====================

struct ClassEntry {
    Class** out;
    const char* name;
    const char* ns;
    const char* assembly;
    const char* outer;
};

struct FieldEntry {
    int32_t* out;
    Class* const* klassSlot;
    std::string_view fieldName;
};

struct MethodEntry {
    void** out;
    Class* const* klassSlot;
    std::string_view methodName;
    int exactArgCount;
    uint32_t requiredFlags;
    bool hasArgTypes;
    std::vector<std::string_view> argTypes;
};

struct IcallEntry {
    void** out;
    const char* signature;
};

struct ClassKey {
    std::string_view assembly;
    std::string_view ns;
    std::string_view name;
    std::string_view outer;

    bool operator==(const ClassKey&) const = default;
};

struct FieldKey {
    Class* klass;
    std::string_view name;

    bool operator==(const FieldKey&) const = default;
};

struct MethodKey {
    Class* klass;
    std::string_view name;
    int exactArgCount;
    uint32_t requiredFlags;
    bool hasArgTypes;
    std::vector<std::string_view> argTypes;

    bool operator==(const MethodKey&) const = default;
};

void HashCombine(size_t& seed, size_t value) {
    seed ^= value + 0x9e3779b97f4a7c15ull + (seed << 6) + (seed >> 2);
}

struct ClassKeyHash {
    size_t operator()(const ClassKey& k) const {
        size_t h = 0;
        HashCombine(h, std::hash<std::string_view>{}(k.assembly));
        HashCombine(h, std::hash<std::string_view>{}(k.ns));
        HashCombine(h, std::hash<std::string_view>{}(k.name));
        HashCombine(h, std::hash<std::string_view>{}(k.outer));
        return h;
    }
};

struct FieldKeyHash {
    size_t operator()(const FieldKey& k) const {
        size_t h = std::hash<void*>{}(k.klass);
        HashCombine(h, std::hash<std::string_view>{}(k.name));
        return h;
    }
};

struct MethodKeyHash {
    size_t operator()(const MethodKey& k) const {
        size_t h = std::hash<void*>{}(k.klass);
        HashCombine(h, std::hash<std::string_view>{}(k.name));
        HashCombine(h, std::hash<int>{}(k.exactArgCount));
        HashCombine(h, std::hash<uint32_t>{}(k.requiredFlags));
        HashCombine(h, std::hash<bool>{}(k.hasArgTypes));
        for (std::string_view arg : k.argTypes) {
            HashCombine(h, std::hash<std::string_view>{}(arg));
        }
        return h;
    }
};

using ClassSlotMap = std::unordered_map<Class* const*, const ClassEntry*>;

// ==================== Internal State ====================

// Function-local statics avoid static init order issues across TUs.
std::vector<ClassEntry>& ClassQueue() {
    static std::vector<ClassEntry> queue;
    return queue;
}

std::vector<FieldEntry>& FieldQueue() {
    static std::vector<FieldEntry> queue;
    return queue;
}

std::vector<MethodEntry>& MethodQueue() {
    static std::vector<MethodEntry> queue;
    return queue;
}

std::vector<IcallEntry>& IcallQueue() {
    static std::vector<IcallEntry> queue;
    return queue;
}

std::unordered_map<std::string_view, Image*> imageIndex;
std::atomic<bool> resolveDone{false};
std::atomic<ResolveFailHandler> failHandler{nullptr};

// ==================== Implementation & Slices ====================

std::string FormatClassLabel(const ClassSlotMap& slotMap, Class* const* klassSlot) {
    if (auto it = slotMap.find(klassSlot); it != slotMap.end()) {
        const ClassEntry& c = *it->second;
        if (c.outer && *c.outer) {
            return std::format("{}.{}+{}", c.ns, c.outer, c.name);
        }
        return (!c.ns || !*c.ns) ? std::string(c.name) : std::format("{}.{}", c.ns, c.name);
    }
    return "<unknown>";
}

void BuildImageIndex() {
    imageIndex.clear();
    Domain* domain = domain_get();
    if (!domain) return;

    size_t count = 0;
    Assembly** assemblies = domain_get_assemblies(domain, &count);
    imageIndex.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        if (!assemblies[i]) continue;
        Image* image = assembly_get_image(assemblies[i]);
        if (!image) continue;
        const char* rawName = image_get_name(image);
        if (!rawName) continue;
        std::string_view name = rawName;
        if (name.ends_with(".dll")) {
            name.remove_suffix(4);
        }
        imageIndex[name] = image;
    }
}

// -------------------- Class Pass --------------------

int ResolveClasses(ClassSlotMap& slotMap, std::vector<std::string>& errors) {
    std::unordered_map<ClassKey, Class*, ClassKeyHash> cache;
    auto& queue = ClassQueue();
    cache.reserve(queue.size());
    slotMap.reserve(queue.size());

    for (const ClassEntry& entry : queue) {
        slotMap.emplace(entry.out, &entry);
        const ClassKey key{
            .assembly = entry.assembly,
            .ns       = entry.ns,
            .name     = entry.name,
            .outer    = entry.outer ? std::string_view(entry.outer) : std::string_view{},
        };
        if (auto it = cache.find(key); it != cache.end()) {
            *entry.out = it->second;
            continue;
        }

        Image* image = FindImage(entry.assembly);
        Class* resolved = nullptr;
        if (!image) {
            errors.push_back(std::format(
                "[class] assembly not found: {} (for {}.{})",
                entry.assembly, entry.ns, entry.name
            ));
        } else if (entry.outer && *entry.outer) {
            Class* outerKlass = class_from_name(image, entry.ns, entry.outer);
            if (!outerKlass) {
                errors.push_back(std::format(
                    "[class] outer class not found: {}.{}",
                    entry.ns, entry.outer
                ));
            } else {
                resolved = FindNestedClass(outerKlass, entry.name);
                if (!resolved) {
                    errors.push_back(std::format(
                        "[class] nested class not found: {}.{}+{}",
                        entry.ns, entry.outer, entry.name
                    ));
                }
            }
        } else {
            resolved = class_from_name(image, entry.ns, entry.name);
            if (!resolved) {
                errors.push_back(std::format("[class] not found: {}.{}", entry.ns, entry.name));
            }
        }

        cache.emplace(key, resolved);
        *entry.out = resolved;
    }

    return static_cast<int>(cache.size());
}

// -------------------- Field Pass --------------------

int ResolveFields(const ClassSlotMap& slotMap, std::vector<std::string>& errors) {
    std::unordered_map<FieldKey, int32_t, FieldKeyHash> cache;
    auto& queue = FieldQueue();
    cache.reserve(queue.size());

    for (const FieldEntry& entry : queue) {
        Class* klass = entry.klassSlot ? *entry.klassSlot : nullptr;
        if (!klass) {
            errors.push_back(std::format(
                "[field] parent class not resolved: {}::{}",
                FormatClassLabel(slotMap, entry.klassSlot), entry.fieldName
            ));
            continue;
        }

        const FieldKey key{.klass = klass, .name = entry.fieldName};
        if (auto it = cache.find(key); it != cache.end()) {
            *entry.out = it->second;
            continue;
        }

        const auto foundOffset = FindFieldOffset(klass, entry.fieldName);
        if (!foundOffset) {
            errors.push_back(std::format(
                "[field] not found: {}::{}",
                FormatClassLabel(slotMap, entry.klassSlot), entry.fieldName
            ));
        }

        const int32_t offset = foundOffset.value_or(-1);
        cache.emplace(key, offset);
        *entry.out = offset;
    }

    return static_cast<int>(cache.size());
}

// -------------------- Method Pass --------------------

std::vector<MethodInfo*> CollectMethods(Class* klass) {
    std::vector<MethodInfo*> out;
    void* iter = nullptr;
    while (MethodInfo* method = class_get_methods(klass, &iter)) {
        out.push_back(method);
    }
    return out;
}

bool MethodMatches(const MethodInfo* method, const MethodEntry& entry) {
    const char* name = method_get_name(method);
    if (!name || std::string_view(name) != entry.methodName) return false;

    const uint32_t flags = method_get_flags(method, nullptr);
    if ((flags & entry.requiredFlags) != entry.requiredFlags) return false;

    const int32_t paramCount = method_get_param_count(method);
    if (entry.hasArgTypes) {
        if (std::cmp_not_equal(paramCount, entry.argTypes.size())) return false;
        for (size_t i = 0; i < entry.argTypes.size(); ++i) {
            const std::string_view want = entry.argTypes[i];
            if (want.empty() || want == "*") continue;
            if (!MethodParamMatches(method, static_cast<uint32_t>(i), want)) return false;
        }
        return true;
    }

    return entry.exactArgCount < 0 || paramCount == entry.exactArgCount;
}

int ResolveMethods(
    const ClassSlotMap& slotMap,
    std::vector<std::string>& errors,
    std::vector<std::string>& warnings
) {
    std::unordered_map<Class*, std::vector<MethodInfo*>> methodTableCache;
    std::unordered_map<MethodKey, void*, MethodKeyHash> resultCache;
    auto& queue = MethodQueue();
    resultCache.reserve(queue.size());

    for (const MethodEntry& entry : queue) {
        Class* klass = entry.klassSlot ? *entry.klassSlot : nullptr;
        if (!klass) {
            errors.push_back(std::format(
                "[method] parent class not resolved: {}::{}",
                FormatClassLabel(slotMap, entry.klassSlot), entry.methodName
            ));
            continue;
        }

        MethodKey key{
            .klass         = klass,
            .name          = entry.methodName,
            .exactArgCount = entry.exactArgCount,
            .requiredFlags = entry.requiredFlags,
            .hasArgTypes   = entry.hasArgTypes,
            .argTypes      = entry.argTypes,
        };
        if (auto it = resultCache.find(key); it != resultCache.end()) {
            *entry.out = it->second;
            continue;
        }

        auto [tableIt, inserted] = methodTableCache.try_emplace(klass);
        if (inserted) {
            tableIt->second = CollectMethods(klass);
        }

        MethodInfo* firstMatch = nullptr;
        int matchCount = 0;
        for (MethodInfo* method : tableIt->second) {
            if (!MethodMatches(method, entry)) continue;
            ++matchCount;
            if (!firstMatch) firstMatch = method;
        }

        void* fnPtr = MethodPointer(firstMatch);
        if (!fnPtr) {
            errors.push_back(std::format(
                "[method] not found: {}::{}",
                FormatClassLabel(slotMap, entry.klassSlot), entry.methodName
            ));
        } else if (matchCount > 1 && !entry.hasArgTypes) {
            warnings.push_back(std::format(
                "[method] ambiguous: {}::{} matched {} overloads; using first — specify argTypes to disambiguate",
                FormatClassLabel(slotMap, entry.klassSlot), entry.methodName, matchCount
            ));
        }

        resultCache.emplace(std::move(key), fnPtr);
        *entry.out = fnPtr;
    }

    return static_cast<int>(resultCache.size());
}

// -------------------- Icall Pass --------------------

int ResolveIcalls(std::vector<std::string>& errors) {
    std::unordered_map<std::string_view, void*> cache;
    auto& queue = IcallQueue();
    cache.reserve(queue.size());

    for (const IcallEntry& entry : queue) {
        if (auto it = cache.find(entry.signature); it != cache.end()) {
            *entry.out = it->second;
            continue;
        }

        void* fnPtr = resolve_icall(entry.signature);
        if (!fnPtr) {
            errors.push_back(std::format("[icall] not found: {}", entry.signature));
        }

        cache.emplace(entry.signature, fnPtr);
        *entry.out = fnPtr;
    }

    return static_cast<int>(cache.size());
}

void WarnIfLate(const char* kind, const char* name) {
    if (resolveDone.load(std::memory_order_acquire)) {
        log_write<true>("[il2cpp] {} '{}' registered AFTER ResolveAll — never resolves\n", kind, name);
    }
}

} // namespace

// ==================== Registration Bridge ====================

namespace detail {

void RegisterClassEntry(const ClassSpec& spec) {
    WarnIfLate("AutoClass", spec.name);
    ClassQueue().push_back({
        .out      = spec.out,
        .name     = spec.name,
        .ns       = spec.ns,
        .assembly = spec.assembly,
        .outer    = spec.outer,
    });
}

void RegisterField(int32_t* out, Class* const* klassSlot, const char* fieldName) {
    WarnIfLate("AutoField", fieldName);
    FieldQueue().push_back({
        .out       = out,
        .klassSlot = klassSlot,
        .fieldName = fieldName,
    });
}

void RegisterMethod(const MethodSpec& spec) {
    WarnIfLate("AutoMethod", spec.methodName);
    std::vector<std::string_view> types;
    if (!spec.argTypes.empty()) {
        types.reserve(spec.argTypes.size());
        for (const char* t : spec.argTypes) {
            types.emplace_back(t ? t : "");
        }
    }
    MethodQueue().push_back({
        .out           = spec.out,
        .klassSlot     = spec.klassSlot,
        .methodName    = spec.methodName,
        .exactArgCount = spec.exactArgCount,
        .requiredFlags = spec.requiredFlags,
        .hasArgTypes   = !spec.argTypes.empty(),
        .argTypes      = std::move(types),
    });
}

void RegisterIcall(void** out, const char* signature) {
    WarnIfLate("AutoIcall", signature);
    IcallQueue().push_back({
        .out       = out,
        .signature = signature,
    });
}

void ReportUnresolved(const char* label) {
    log_write<true>("[il2cpp] ERROR: '{}' not resolved — returning default\n", label);
    if (auto handler = failHandler.load(std::memory_order_acquire)) {
        handler(label);
    }
}

} // namespace detail

// ==================== Public API ====================

void SetResolveFailHandler(ResolveFailHandler handler) {
    failHandler.store(handler, std::memory_order_release);
}

ResolveReport ResolveAll() {
    BuildImageIndex();

    ClassSlotMap slotMap;
    std::vector<std::string> errors;
    std::vector<std::string> warnings;

    const size_t totalClasses = ClassQueue().size();
    const size_t totalFields  = FieldQueue().size();
    const size_t totalMethods = MethodQueue().size();
    const size_t totalIcalls  = IcallQueue().size();

    const int uniqueClasses = ResolveClasses(slotMap, errors);
    const int uniqueFields  = ResolveFields(slotMap, errors);
    const int uniqueMethods = ResolveMethods(slotMap, errors, warnings);
    const int uniqueIcalls  = ResolveIcalls(errors);

    resolveDone.store(true, std::memory_order_release);

    // Release temporary registration queues once batch resolution is sealed.
    ClassQueue().clear();
    ClassQueue().shrink_to_fit();
    FieldQueue().clear();
    FieldQueue().shrink_to_fit();
    MethodQueue().clear();
    MethodQueue().shrink_to_fit();
    IcallQueue().clear();
    IcallQueue().shrink_to_fit();

    log_write<true>(
        "[il2cpp] ResolveAll: {} classes ({} unique), {} fields ({} unique), "
        "{} methods ({} unique), {} icalls ({} unique) — {} error(s), {} warning(s)\n",
        totalClasses, uniqueClasses,
        totalFields, uniqueFields,
        totalMethods, uniqueMethods,
        totalIcalls, uniqueIcalls,
        errors.size(), warnings.size()
    );

    for (const auto& msg : errors) {
        log_write<true>("[il2cpp]   ERR  {}\n", msg);
    }
    for (const auto& msg : warnings) {
        log_write<true>("[il2cpp]   WARN {}\n", msg);
    }

    return {
        .errors   = static_cast<int>(errors.size()),
        .warnings = static_cast<int>(warnings.size()),
    };
}

Image* FindImage(std::string_view assembly) {
    if (assembly.empty()) return nullptr;
    if (auto it = imageIndex.find(assembly); it != imageIndex.end()) {
        return it->second;
    }
    return nullptr;
}

Class* FindClass(std::string_view name, std::string_view ns, std::string_view assembly) {
    if (name.empty() || assembly.empty()) return nullptr;
    Image* image = FindImage(assembly);
    if (!image) return nullptr;
    const std::string nsOwned(ns);
    const std::string nameOwned(name);
    return class_from_name(image, nsOwned.c_str(), nameOwned.c_str());
}

Class* FindNestedClass(Class* outer, std::string_view name) {
    if (!outer || name.empty()) return nullptr;
    void* iter = nullptr;
    while (Class* nested = class_get_nested_types(outer, &iter)) {
        const char* nestedName = class_get_name(nested);
        if (nestedName && std::string_view(nestedName) == name) return nested;
    }
    return nullptr;
}

Field* FindField(Class* klass, std::string_view name) {
    if (!klass || name.empty()) return nullptr;
    void* iter = nullptr;
    while (Field* field = class_get_fields(klass, &iter)) {
        // Skip static fields: their offset is 0 (object header).
        if ((static_cast<uint32_t>(field_get_flags(field)) & kStaticFlag) != 0) continue;
        const char* fieldName = field_get_name(field);
        if (fieldName && std::string_view(fieldName) == name) return field;
    }
    return nullptr;
}

std::optional<int32_t> FindFieldOffset(Class* klass, std::string_view name) {
    if (Field* field = FindField(klass, name)) {
        return field_get_offset(field);
    }
    return std::nullopt;
}

bool TypeNameMatches(Type* type, std::string_view want) {
    if (!type || want.empty()) return false;
    char* name = type_get_name(type);
    if (!name) return false;
    const bool match = (std::string_view(name) == want);
    free_mem(name);
    return match;
}

bool MethodReturns(const MethodInfo* method, std::string_view typeName) {
    return method && TypeNameMatches(method_get_return_type(method), typeName);
}

bool MethodParamMatches(const MethodInfo* method, uint32_t index, std::string_view typeName) {
    return method && TypeNameMatches(method_get_param(method, index), typeName);
}

std::optional<int32_t> DynamicField::Resolve(void* objOrKlass, bool isInstance) {
    if (offset_ >= 0) return offset_;
    if (attempted_ || !objOrKlass) return std::nullopt;

    attempted_ = true;
    Class* klass = isInstance ? ObjectClass(objOrKlass) : static_cast<Class*>(objOrKlass);
    for (; klass; klass = class_get_parent(klass)) {
        if (const auto found = FindFieldOffset(klass, name_)) {
            offset_ = *found;
            log_write<true>("[il2cpp] Resolved DynamicField '{}' -> 0x{:X}\n", name_, offset_);
            return offset_;
        }
    }

    log_write<true>("[il2cpp] Failed to resolve DynamicField '{}'\n", name_);
    return std::nullopt;
}

} // namespace il2cpp
