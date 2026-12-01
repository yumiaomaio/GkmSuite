#pragma once

#include <windows.h>

namespace Window::Hooks {

void SetActive(bool active);
void SetLayoutBounds(const RECT& bounds);
void SetAspectRatio(float width, float height);

} // namespace Window::Hooks
