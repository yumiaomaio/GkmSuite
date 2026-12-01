#pragma once

#include "core/config/base.hpp"

namespace Config {

struct SafeAreaConfigGroup : ConfigGroup {
    SafeAreaConfigGroup() : ConfigGroup(L"safe_area_config.json") {}

    ConfigBool enabled{*this, false, L"enabled"};
    ConfigFloat top{*this, 80.0f, L"top"};
    ConfigFloat bottom{*this, 0.0f, L"bottom"};
    ConfigFloat left{*this, 0.0f, L"left"};
    ConfigFloat right{*this, 0.0f, L"right"};
    ConfigBool hookScreen{*this, true, L"hook_screen"};
    ConfigBool hookAnchor{*this, true, L"hook_anchor"};
    ConfigBool forceAdv{*this, true, L"force_adv"};
};

inline SafeAreaConfigGroup safeArea;

} // namespace Config
