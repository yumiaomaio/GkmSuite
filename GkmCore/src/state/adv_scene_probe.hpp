#pragma once

#include "core/util/event.hpp"

namespace State::AdvScene {

inline Event<void()> Scene2DChanged;

bool Is2D();
void Refresh2DState();

} // namespace State::AdvScene
