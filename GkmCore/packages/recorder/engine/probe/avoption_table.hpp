#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "recorder/common/option_kind.hpp"

namespace record {

// Built once per encoder from codec->priv_class; vector contents are cached until shutdown.

struct AvOptionEnumInfo {
    std::string name;
    std::int64_t value = 0;
    std::string help;
};

struct AvOptionInfo {
    std::string name;
    std::string help;
    std::string unit;
    OptionKind kind = OptionKind::Int;
    double min = 0.0;
    double max = 0.0;
    bool hasRange = false;
    std::string defaultText;
    std::vector<AvOptionEnumInfo> enums;
};

namespace AvOptionCatalog {

const std::vector<AvOptionInfo>* Describe(const char* encoderName);

} // namespace AvOptionCatalog

} // namespace record
