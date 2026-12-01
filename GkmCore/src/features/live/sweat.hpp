#pragma once

#include "core/config/enums.hpp"
#include "core/util/event.hpp"

namespace Live::Sweat {

using Mode = Config::Enums::LiveSweatRemove;

inline Event<void(Mode)> Changed;

// save=false applies a temporary in-memory override without persisting to disk.
void SetMode(Mode mode, bool save);
void Cycle(bool save = true);
Mode GetMode();

} // namespace Live::Sweat
