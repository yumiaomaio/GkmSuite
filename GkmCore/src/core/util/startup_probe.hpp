#pragma once

#include <windows.h>

namespace StartupProbe {

void Arm(HMODULE gameAssembly);
[[nodiscard]] bool TryClaimWindowAttach();
void Shutdown(bool isProcessTerminate);
[[nodiscard]] bool IsAborted();

} // namespace StartupProbe
