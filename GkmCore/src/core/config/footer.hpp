#pragma once

#include "core/config/base.hpp"

namespace Config {

struct FooterData {
    bool enabled = true;
    float gather = 1.10f;
    float scale = 0.60f;
    float gap = 0.0f;
    float y = -20.0f;

    float leftX = 0.0f;
    float leftY = 0.0f;
    float leftScale = 1.0f;

    float rightX = 0.0f;
    float rightY = 0.0f;
    float rightScale = 1.0f;
};

struct FooterConfigGroup : ConfigGroup {
    FooterConfigGroup() : ConfigGroup(L"footer_config.json") {}

    ConfigBool  enabled{ *this, true, L"enabled" };
    ConfigFloat gather{ *this, 1.1f, L"gather" };
    ConfigFloat scale{ *this, 0.6f, L"scale" };
    ConfigFloat gap{ *this, 0.0f, L"gap" };
    ConfigFloat y{ *this, -20.0f, L"y" };

    ConfigFloat leftX{ *this, 0.0f, L"left_x" };
    ConfigFloat leftY{ *this, 0.0f, L"left_y" };
    ConfigFloat leftScale{ *this, 1.0f, L"left_scale" };

    ConfigFloat rightX{ *this, 0.0f, L"right_x" };
    ConfigFloat rightY{ *this, 0.0f, L"right_y" };
    ConfigFloat rightScale{ *this, 1.0f, L"right_scale" };

    operator FooterData() const {
        return {
            enabled.value, gather.value, scale.value, gap.value, y.value,
            leftX.value, leftY.value, leftScale.value,
            rightX.value, rightY.value, rightScale.value
        };
    }

    FooterConfigGroup& operator=(const FooterData& d) {
        enabled = d.enabled;
        gather = d.gather;
        scale = d.scale;
        gap = d.gap;
        y = d.y;
        leftX = d.leftX;
        leftY = d.leftY;
        leftScale = d.leftScale;
        rightX = d.rightX;
        rightY = d.rightY;
        rightScale = d.rightScale;
        return *this;
    }
};

inline FooterConfigGroup footer;

} // namespace Config
