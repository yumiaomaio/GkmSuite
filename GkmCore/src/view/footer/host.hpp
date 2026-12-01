#pragma once

#include "core/config/footer.hpp"

using FooterConfigData = Config::FooterData;

namespace FooterHost {

void Initialize();
void Toggle();
void UpdateConfig();

} // namespace FooterHost
