#pragma once

#include <windows.h>

#include <filesystem>
#include <mutex>
#include <string>
#include <type_traits>

#include "core/util/log.hpp"
#include "libultrahdr/ultrahdr_api.h"

namespace HdrPhoto::Uhdr {

struct Api {
    decltype(&::uhdr_create_encoder)                        create_encoder = nullptr;
    decltype(&::uhdr_release_encoder)                       release_encoder = nullptr;
    decltype(&::uhdr_enc_set_raw_image)                     set_raw_image = nullptr;
    decltype(&::uhdr_enc_set_quality)                       set_quality = nullptr;
    decltype(&::uhdr_enc_set_gainmap_scale_factor)          set_gainmap_scale_factor = nullptr;
    decltype(&::uhdr_enc_set_using_multi_channel_gainmap)   set_multi_channel_gainmap = nullptr;
    decltype(&::uhdr_enc_set_min_max_content_boost)         set_min_max_content_boost = nullptr;
    decltype(&::uhdr_enc_set_target_display_peak_brightness) set_target_peak_nits = nullptr;
    decltype(&::uhdr_enc_set_output_format)                 set_output_format = nullptr;
    decltype(&::uhdr_encode)                                encode = nullptr;
    decltype(&::uhdr_get_encoded_stream)                    get_encoded_stream = nullptr;
    decltype(&::is_uhdr_image)                              is_uhdr_image = nullptr;
    decltype(&::uhdr_create_decoder)                        create_decoder = nullptr;
    decltype(&::uhdr_release_decoder)                       release_decoder = nullptr;
    decltype(&::uhdr_dec_set_image)                         dec_set_image = nullptr;
    decltype(&::uhdr_dec_probe)                             dec_probe = nullptr;
    decltype(&::uhdr_dec_get_image_width)                   dec_get_image_width = nullptr;
    decltype(&::uhdr_dec_get_image_height)                  dec_get_image_height = nullptr;
    decltype(&::uhdr_dec_get_gainmap_width)                 dec_get_gainmap_width = nullptr;
    decltype(&::uhdr_dec_get_gainmap_height)                dec_get_gainmap_height = nullptr;
};

namespace detail {

inline HMODULE& Module() {
    static HMODULE module = nullptr;
    return module;
}

inline Api& MutableApi() {
    static Api api;
    return api;
}

inline std::mutex& Mutex() {
    static std::mutex mutex;
    return mutex;
}

inline std::wstring Widen(const char* text) {
    if (!text || !*text) return {};
    const int length = static_cast<int>(std::char_traits<char>::length(text));
    const int needed = MultiByteToWideChar(CP_ACP, 0, text, length, nullptr, 0);
    if (needed <= 0) return {};
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_ACP, 0, text, length, out.data(), needed);
    return out;
}

// Module directory first (next to winmm.dll), the recorder-style data dir as a fallback.
inline HMODULE OpenDll(const std::filesystem::path& moduleDir) {
    if (!moduleDir.empty()) {
        const std::filesystem::path candidates[] = {
            moduleDir / L"uhdr.dll",
            moduleDir / CONFIG_DIR / L"libultrahdr" / L"uhdr.dll",
        };
        std::error_code ec;
        for (const std::filesystem::path& candidate : candidates) {
            if (!std::filesystem::exists(candidate, ec)) continue;
            if (HMODULE module = LoadLibraryExW(candidate.wstring().c_str(), nullptr,
                                                LOAD_WITH_ALTERED_SEARCH_PATH)) {
                log_write<true>(L"[uhdr] loaded '{}'\n", candidate.wstring());
                return module;
            }
            log_write<true>(L"[uhdr] LoadLibraryExW failed for {} (err={})\n", candidate.wstring(),
                            GetLastError());
        }
    }
    if (HMODULE module = LoadLibraryExW(L"uhdr.dll", nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        module) {
        return module;
    }
    log_write<true>(L"[uhdr] uhdr.dll not found (err={}), Ultra HDR export disabled\n",
                    GetLastError());
    return nullptr;
}

template <typename Fn>
inline bool Bind(HMODULE module, const char* name, Fn& fn) {
    if (fn) return true;
    fn = reinterpret_cast<Fn>(GetProcAddress(module, name));
    if (!fn) {
        log_write<true>(L"[uhdr] missing export {}, Ultra HDR export disabled\n", Widen(name));
        return false;
    }
    return true;
}

}  // namespace detail

inline bool Ready() {
    std::scoped_lock lock(detail::Mutex());
    const Api& api = detail::MutableApi();
    return api.create_encoder && api.release_encoder && api.set_raw_image && api.encode &&
           api.get_encoded_stream;
}

inline Api Get() {
    std::scoped_lock lock(detail::Mutex());
    return detail::MutableApi();
}

inline bool Load(const std::filesystem::path& moduleDir) {
    std::scoped_lock lock(detail::Mutex());
    {
        const Api& api = detail::MutableApi();
        if (api.create_encoder && api.release_encoder && api.set_raw_image && api.encode &&
            api.get_encoded_stream) {
            return true;
        }
    }
    if (detail::Module()) return false;  // half-bound module from an earlier failure

    const HMODULE module = detail::OpenDll(moduleDir);
    if (!module) return false;

    Api& api = detail::MutableApi();
    bool ok = true;
    ok = ok && detail::Bind(module, "uhdr_create_encoder", api.create_encoder);
    ok = ok && detail::Bind(module, "uhdr_release_encoder", api.release_encoder);
    ok = ok && detail::Bind(module, "uhdr_enc_set_raw_image", api.set_raw_image);
    ok = ok && detail::Bind(module, "uhdr_enc_set_quality", api.set_quality);
    ok = ok && detail::Bind(module, "uhdr_enc_set_gainmap_scale_factor",
                            api.set_gainmap_scale_factor);
    ok = ok && detail::Bind(module, "uhdr_enc_set_using_multi_channel_gainmap",
                            api.set_multi_channel_gainmap);
    ok = ok && detail::Bind(module, "uhdr_enc_set_min_max_content_boost",
                            api.set_min_max_content_boost);
    ok = ok && detail::Bind(module, "uhdr_enc_set_target_display_peak_brightness",
                            api.set_target_peak_nits);
    ok = ok && detail::Bind(module, "uhdr_enc_set_output_format", api.set_output_format);
    ok = ok && detail::Bind(module, "uhdr_encode", api.encode);
    ok = ok && detail::Bind(module, "uhdr_get_encoded_stream", api.get_encoded_stream);
    // Optional: only used for post-encode validation.
    detail::Bind(module, "is_uhdr_image", api.is_uhdr_image);
    detail::Bind(module, "uhdr_create_decoder", api.create_decoder);
    detail::Bind(module, "uhdr_release_decoder", api.release_decoder);
    detail::Bind(module, "uhdr_dec_set_image", api.dec_set_image);
    detail::Bind(module, "uhdr_dec_probe", api.dec_probe);
    detail::Bind(module, "uhdr_dec_get_image_width", api.dec_get_image_width);
    detail::Bind(module, "uhdr_dec_get_image_height", api.dec_get_image_height);
    detail::Bind(module, "uhdr_dec_get_gainmap_width", api.dec_get_gainmap_width);
    detail::Bind(module, "uhdr_dec_get_gainmap_height", api.dec_get_gainmap_height);

    if (!ok) {
        FreeLibrary(module);
        api = {};
        return false;
    }

    detail::Module() = module;
    log_write<true>(L"[uhdr] libultrahdr bound from uhdr.dll (Ultra HDR export enabled)\n");
    return true;
}

inline void Unload() {
    std::scoped_lock lock(detail::Mutex());
    if (HMODULE module = detail::Module(); module) {
        FreeLibrary(module);
        detail::Module() = nullptr;
    }
    detail::MutableApi() = {};
}

}  // namespace HdrPhoto::Uhdr
