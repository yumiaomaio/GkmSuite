/**
 * @file base.cpp
 * @brief JSON persistence and logging for self-registering ConfigGroup fields.
 *
 * Key Mechanisms:
 * - Comment-Tolerant JSON: Parses per-group config files with JSON comments ignored and falls
 *   back to per-field defaults on invalid values without aborting load.
 */

#include "core/config/base.hpp"
#include "core/util/log.hpp"

#include <windows.h>

#include <filesystem>
#include <string>
#include <string_view>

namespace Config {
namespace {

// ==================== Constants & Types ====================

constexpr bool kLog = true;

// ==================== Implementation & Slices ====================

std::string ReadConfigFile(const std::wstring& path) {
    HANDLE h = CreateFileW(
        path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr
    );
    if (h == INVALID_HANDLE_VALUE) return {};
    const DWORD size = GetFileSize(h, nullptr);
    if (size == INVALID_FILE_SIZE || size == 0) {
        CloseHandle(h);
        return {};
    }
    std::string content(size, '\0');
    DWORD read = 0;
    const BOOL ok = ::ReadFile(h, content.data(), size, &read, nullptr);
    CloseHandle(h);
    if (!ok) return {};
    content.resize(read);
    return content;
}

void WriteConfigFile(const std::wstring& path, const std::string& text) {
    HANDLE h = CreateFileW(
        path.c_str(), GENERIC_WRITE, 0, nullptr,
        CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr
    );
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    ::WriteFile(h, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
    CloseHandle(h);
}

std::string FieldKey(const ConfigField* f) {
    return wstr_to_utf8(f->key);
}

} // namespace

// ==================== Public API ====================

ConfigGroup::ConfigGroup(std::wstring_view file) : fileName(file) {}

std::wstring ConfigGroup::GetPath() const {
    const auto dir = DllDir();
    const auto configDir = dir.empty() ? std::filesystem::path(CONFIG_DIR) : std::filesystem::path(dir) / CONFIG_DIR;
    CreateDirectoryW(configDir.c_str(), nullptr);
    return (configDir / fileName).wstring();
}

int ConfigGroup::Load() {
    const auto text = ReadConfigFile(GetPath());
    if (text.empty()) {
        log_write<kLog>(L"[config] No {} found, using defaults\n", fileName);
        return 0;
    }

    const auto doc = nlohmann::ordered_json::parse(text, nullptr, false, true);
    if (doc.is_discarded() || !doc.is_object()) {
        log_write<kLog>("[config] invalid JSON in {} — keeping defaults\n", wstr_to_utf8(fileName));
        return 1;
    }

    int loaded = 0;
    int failures = 0;
    for (auto* f : fields) {
        const std::string key = FieldKey(f);
        auto it = doc.find(key);
        if (it == doc.end()) continue;

        if (f->fromJson(*it)) {
            ++loaded;
        } else {
            ++failures;
            log_write<kLog>(
                "[config] invalid JSON value '{}' for {} in {} — keeping default\n",
                it->dump(), key, wstr_to_utf8(fileName)
            );
        }
    }
    log_write<kLog>("[config] Loaded {} settings from {}\n", loaded, wstr_to_utf8(fileName));
    return failures;
}

void ConfigGroup::Save() const {
    nlohmann::ordered_json root = nlohmann::ordered_json::object();
    for (auto* f : fields) {
        root[FieldKey(f)] = f->toJson();
    }
    WriteConfigFile(GetPath(), root.dump(2) + '\n');
}

void ConfigGroup::Reset() {
    for (auto* f : fields) f->reset();
    Save();
}

void ConfigGroup::DumpToLog() const {
    std::string out;
    for (size_t i = 0; i < fields.size(); ++i) {
        if (i > 0) out += ", ";
        out += FieldKey(fields[i]);
        out += '=';
        out += fields[i]->toValueString();
    }
    log_write<kLog>("[config] {}\n", out);
}

ConfigGroup& MainGroup() {
    static ConfigGroup mainGroup(L"config.json");
    return mainGroup;
}

int LoadConfig() {
    return MainGroup().Load();
}

void SaveConfig() {
    MainGroup().Save();
}

void ResetConfigToDefaults() {
    MainGroup().Reset();
}

} // namespace Config
