#pragma once

#include "core/config/enums.hpp"

#include <nlohmann/json.hpp>

#include <charconv>
#include <cmath>
#include <concepts>
#include <cstdint>
#include <cstdio>
#include <format>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>
#include <vector>

namespace Config {

struct ConfigField;
struct ConfigGroup;

ConfigGroup& MainGroup();

// ==================== ConfigGroup ====================

struct ConfigGroup {
    std::wstring fileName;
    std::vector<ConfigField*> fields;

    explicit ConfigGroup(std::wstring_view file);
    virtual ~ConfigGroup() = default;

    std::wstring GetPath() const;
    int Load();
    void Save() const;
    void Reset();
    void DumpToLog() const;

    void registerField(ConfigField* f) {
        fields.push_back(f);
    }
};

// ==================== ConfigField ====================

struct ConfigField {
    std::wstring_view key;

    ConfigField(ConfigGroup& g, std::wstring_view k) : key(k) {
        g.registerField(this);
    }
    explicit ConfigField(std::wstring_view k) : ConfigField(MainGroup(), k) {}

    ConfigField(const ConfigField&) = delete;
    ConfigField& operator=(const ConfigField&) = delete;
    virtual ~ConfigField() = default;

    virtual void reset() {}

    virtual std::string toValueString() const { return {}; }
    virtual bool fromValueString(const std::string_view& s) { return false; }

    virtual nlohmann::ordered_json toJson() const { return nullptr; }
    virtual bool fromJson(const nlohmann::ordered_json& v) { return false; }

    static std::vector<ConfigField*>& all() {
        return MainGroup().fields;
    }
};

template <typename T>
struct ConfigValue : ConfigField {
    T value;
    const T defaultValue;

    ConfigValue(ConfigGroup& g, T def, std::wstring_view k)
        : ConfigField(g, k), value(def), defaultValue(std::move(def)) {}
    ConfigValue(T def, std::wstring_view k)
        : ConfigField(k), value(def), defaultValue(std::move(def)) {}

    operator const T&() const { return value; }
    ConfigValue& operator=(T v) {
        value = std::move(v);
        return *this;
    }

    friend bool operator==(const ConfigValue& a, const ConfigValue& b) { return a.value == b.value; }

    template <typename U>
    requires std::same_as<U, T> ||
             (std::is_same_v<T, std::string> && std::convertible_to<const U&, std::string_view>)
    friend bool operator==(const ConfigValue& a, const U& b) {
        return a.value == b;
    }

    std::string toValueString() const override {
        if constexpr (std::is_same_v<T, bool>) {
            return value ? "true" : "false";
        } else if constexpr (std::is_same_v<T, int>) {
            return std::to_string(value);
        } else if constexpr (std::is_same_v<T, float>) {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%.2f", value);
            return buf;
        } else if constexpr (std::is_same_v<T, std::string>) {
            return value;
        } else if constexpr (std::is_enum_v<T>) {
            return std::to_string(static_cast<std::underlying_type_t<T>>(value));
        } else {
            static_assert(sizeof(T) == 0, "ConfigValue: unsupported type (bool/int/float/std::string/enum only)");
            return {};
        }
    }

    bool fromValueString(const std::string_view& s) override {
        if constexpr (std::is_same_v<T, bool>) {
            if (s == "true") {
                value = true;
                return true;
            }
            if (s == "false") {
                value = false;
                return true;
            }
            return false;
        } else if constexpr (std::is_same_v<T, int>) {
            int v = 0;
            auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
            if (ec == std::errc{} && ptr == s.data() + s.size()) {
                value = v;
                return true;
            }
            return false;
        } else if constexpr (std::is_same_v<T, float>) {
            float v = 0;
            auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
            if (ec == std::errc{} && ptr == s.data() + s.size()) {
                value = v;
                return true;
            }
            return false;
        } else if constexpr (std::is_same_v<T, std::string>) {
            value.assign(s);
            return true;
        } else if constexpr (std::is_enum_v<T>) {
            using U = std::underlying_type_t<T>;
            U v = 0;
            auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
            if (ec == std::errc{} && ptr == s.data() + s.size() && IsValidEnumUnderlying<T>(v)) {
                value = static_cast<T>(v);
                return true;
            }
            return false;
        } else {
            static_assert(sizeof(T) == 0, "ConfigValue: unsupported type (bool/int/float/std::string/enum only)");
            return false;
        }
    }

    nlohmann::ordered_json toJson() const override {
        if constexpr (std::is_same_v<T, float>) {
            return std::round(static_cast<double>(value) * 100.0) / 100.0;
        } else if constexpr (
            std::is_same_v<T, bool> ||
            std::is_same_v<T, int> ||
            std::is_same_v<T, std::string>
        ) {
            return value;
        } else if constexpr (std::is_enum_v<T>) {
            return static_cast<std::underlying_type_t<T>>(value);
        } else {
            static_assert(sizeof(T) == 0, "ConfigValue: unsupported type (bool/int/float/std::string/enum only)");
            return nullptr;
        }
    }

    bool fromJson(const nlohmann::ordered_json& v) override {
        if constexpr (std::is_same_v<T, bool>) {
            if (v.is_boolean()) {
                value = v.get<bool>();
                return true;
            }
            return false;
        } else if constexpr (std::is_same_v<T, int>) {
            if (v.is_number_integer()) {
                value = v.get<int>();
                return true;
            }
            return false;
        } else if constexpr (std::is_same_v<T, float>) {
            if (v.is_number()) {
                value = v.get<float>();
                return true;
            }
            return false;
        } else if constexpr (std::is_same_v<T, std::string>) {
            if (v.is_string()) {
                value = v.get<std::string>();
                return true;
            }
            return false;
        } else if constexpr (std::is_enum_v<T>) {
            static_assert(ConfigEnumType<T>, "ConfigEnum<T> requires non-bool enum with EnumMax<T> >= EnumMin<T>");
            using U = std::underlying_type_t<T>;
            auto tryAssign = [&](auto raw) {
                if (!std::in_range<U>(raw)) return false;
                const U val = static_cast<U>(raw);
                if (!IsValidEnumUnderlying<T>(val)) return false;
                value = static_cast<T>(val);
                return true;
            };
            if (v.is_number_unsigned()) return tryAssign(v.get<std::uint64_t>());
            if (v.is_number_integer()) return tryAssign(v.get<std::int64_t>());
            return false;
        } else {
            static_assert(sizeof(T) == 0, "ConfigValue: unsupported type (bool/int/float/std::string/enum only)");
            return false;
        }
    }

    void reset() override { value = defaultValue; }
};

using ConfigBool   = ConfigValue<bool>;
using ConfigInt    = ConfigValue<int>;
using ConfigFloat  = ConfigValue<float>;
using ConfigString = ConfigValue<std::string>;

template <ConfigEnumType E>
using ConfigEnum   = ConfigValue<E>;

namespace detail {
template <typename T, bool IsEnum = std::is_enum_v<T>>
struct FormatStorage { using type = T; };
template <typename T>
struct FormatStorage<T, true> { using type = std::underlying_type_t<T>; };
} // namespace detail

template <typename... Fields>
void reset_fields(Fields&... fields) {
    (fields.reset(), ...);
}

inline void reset_all() {
    MainGroup().Reset();
}

} // namespace Config

template <typename T, typename CharT>
struct std::formatter<Config::ConfigValue<T>, CharT>
    : std::formatter<typename Config::detail::FormatStorage<T>::type, CharT> {
    using Base = std::formatter<typename Config::detail::FormatStorage<T>::type, CharT>;
    auto format(const Config::ConfigValue<T>& v, auto& ctx) const {
        if constexpr (std::is_enum_v<T>) {
            return Base::format(static_cast<std::underlying_type_t<T>>(v.value), ctx);
        } else {
            return Base::format(v.value, ctx);
        }
    }
};
