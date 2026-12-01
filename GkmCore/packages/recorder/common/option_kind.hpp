#pragma once

#include <cstdint>
#include <string_view>

namespace record {

// Protocol-owned AVOption value category (decoupled from FFmpeg's AVOptionType ABI integers).
enum class OptionKind : std::uint8_t {
    Int = 0,
    Float = 1,
    Bool = 2,
    String = 3,
    Dict = 4,
};

constexpr std::string_view OptionKindToString(OptionKind kind) {
    switch (kind) {
    case OptionKind::Int:
        return "int";
    case OptionKind::Float:
        return "float";
    case OptionKind::Bool:
        return "bool";
    case OptionKind::String:
        return "string";
    case OptionKind::Dict:
        return "dict";
    }
    return "int";
}

constexpr OptionKind OptionKindFromString(std::string_view text) {
    if (text == "float") return OptionKind::Float;
    if (text == "bool") return OptionKind::Bool;
    if (text == "string") return OptionKind::String;
    if (text == "dict") return OptionKind::Dict;
    return OptionKind::Int;
}

} // namespace record
