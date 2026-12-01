#pragma once

#include "recorder/ipc/protocol.hpp"
#include "recorder/engine/probe/avoption_table.hpp"
#include "recorder/engine/session.hpp"

namespace record_ipc {

inline EncoderSpec FromEngine(const record::EncoderInfo& encoder) {
    EncoderSpec spec;
    spec.name = encoder.name;
    spec.description = encoder.description;
    spec.family = encoder.family;
    spec.hardware = encoder.hardware;
    spec.supports8Bit = encoder.supports8Bit;
    spec.supports10Bit = encoder.supports10Bit;
    spec.pixelFormatMask = static_cast<std::uint32_t>(encoder.pixelFormatMask);
    spec.cuda444 = encoder.cuda444;

    const auto* options = record::AvOptionCatalog::Describe(encoder.name.c_str());
    if (!options) return spec;

    spec.options.reserve(options->size());
    for (const record::AvOptionInfo& source: *options) {
        OptionSpec option;
        option.name = source.name;
        option.help = source.help;
        option.unit = source.unit;
        option.kind = source.kind;
        option.min = source.min;
        option.max = source.max;
        option.hasRange = source.hasRange;
        option.defaultText = source.defaultText;
        option.enums.reserve(source.enums.size());
        for (const record::AvOptionEnumInfo& value: source.enums) {
            option.enums.push_back({value.name, value.value, value.help});
        }
        spec.options.push_back(std::move(option));
    }
    return spec;
}

} // namespace record_ipc
