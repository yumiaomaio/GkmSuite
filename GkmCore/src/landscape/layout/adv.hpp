#pragma once

#include "core/util/event.hpp"

namespace Layout::Adv {
inline Event<void()> Scene2DChanged;

void Apply();
void Restore(bool clearState);
bool Is2DScene();
void Invalidate2DSceneCache();
void Refresh2DSceneState();
} // namespace Layout::Adv
