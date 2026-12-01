#pragma once

#include <cstdint>

#include "recorder/ipc/protocol.hpp"

namespace LiveRecord {

using LookState = record_ipc::LookSnapshot;
using RuntimeState = record_ipc::StateSnapshot;

void RequestStart(record::EncoderSettings settings, record_ipc::LiveOptions live);
void RequestStop();

bool GetCatalogSnapshot(record_ipc::CatalogSpec& out);
RuntimeState GetRuntimeState();
uint64_t GetRuntimeStateVersion();
uint64_t GetRuntimeProgressVersion();

} // namespace LiveRecord
