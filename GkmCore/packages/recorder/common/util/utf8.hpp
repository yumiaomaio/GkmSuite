#pragma once

#include <filesystem>
#include <string>
#include <string_view>

#include <windows.h>

namespace record {

inline std::wstring utf8_to_wstr(std::string_view text) {
    if (text.empty()) return {};
    const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (length <= 0) return {};
    std::wstring out(static_cast<size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), length);
    return out;
}

inline std::string wstr_to_utf8(std::wstring_view text) {
    if (text.empty()) return {};
    const int length =
        WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    if (length <= 0) return {};
    std::string out(static_cast<size_t>(length), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), length, nullptr, nullptr);
    return out;
}

inline std::filesystem::path PathFromUtf8(std::string_view text) {
    return std::filesystem::path(utf8_to_wstr(text));
}

inline std::string PathToUtf8(const std::filesystem::path& path) {
    return wstr_to_utf8(path.wstring());
}

} // namespace record
