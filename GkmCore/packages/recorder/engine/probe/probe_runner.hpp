#pragma once

#include "recorder/engine/session.hpp"

#include <functional>
#include <vector>

namespace record::encode {

std::vector<EncoderInfo> ProbedEncoders();
bool RequestEncoderProbeAsync(ProbeRequest request = {});
void SetProbeCompletionCallback(std::function<void()> callback);

} // namespace record::encode
