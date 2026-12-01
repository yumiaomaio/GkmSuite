#pragma once

#include <windows.h>

namespace record {

// Name of the mod's data directory next to the module. Both this and CONFIG_DIR in
// src/core/util/data_dir.hpp derive from the CMake definition GKMHOOK_DATA_DIR_NAME, which keeps
// the package free of any reverse dependency on src/.
#ifndef GKMHOOK_DATA_DIR_NAME
#define GKMHOOK_DATA_DIR_NAME _GkmSuite
#endif
#ifndef GKMHOOK_STR_
#define GKMHOOK_STR_(x) #x
#define GKMHOOK_STR(x) GKMHOOK_STR_(x)
#endif

inline constexpr auto kDataDirName = L"" GKMHOOK_STR(GKMHOOK_DATA_DIR_NAME);
inline constexpr auto kDataDirNameNarrow = GKMHOOK_STR(GKMHOOK_DATA_DIR_NAME);

// The module that contains the recorder code: the hook DLL in-game, the EXE for the tools.
inline HMODULE ModuleHandle() {
    static HMODULE module = [] {
        HMODULE result = nullptr;
        GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&ModuleHandle), &result
        );
        return result ? result : GetModuleHandleW(nullptr);
    }();
    return module;
}

} // namespace record
