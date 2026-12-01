#pragma once

// Fallback keeps standalone builds (e.g. tools/demo/ui_preview) working when
// GKMHOOK_DATA_DIR_NAME is not defined by CMake.
#ifndef GKMHOOK_DATA_DIR_NAME
#define GKMHOOK_DATA_DIR_NAME _GkmSuite
#endif
#ifndef GKMHOOK_STR_
#define GKMHOOK_STR_(x) #x
#define GKMHOOK_STR(x) GKMHOOK_STR_(x)
#endif

inline constexpr auto CONFIG_DIR = L"" GKMHOOK_STR(GKMHOOK_DATA_DIR_NAME);
