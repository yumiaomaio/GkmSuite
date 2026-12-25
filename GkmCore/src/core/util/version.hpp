#pragma once

// Fallback keeps standalone builds working when GKMHOOK_VERSION is not defined by CMake.
#ifndef GKMHOOK_VERSION
#define GKMHOOK_VERSION 2026.11.30
#endif
#ifndef GKMHOOK_STR_
#define GKMHOOK_STR_(x) #x
#define GKMHOOK_STR(x) GKMHOOK_STR_(x)
#endif

namespace Version {

inline constexpr const char* kVersionUtf8 = GKMHOOK_STR(GKMHOOK_VERSION);
inline constexpr const wchar_t* kVersionWide = L"" GKMHOOK_STR(GKMHOOK_VERSION);

void ScheduleUpdateCheck();
void Shutdown(bool isProcessTerminate);

} // namespace Version
