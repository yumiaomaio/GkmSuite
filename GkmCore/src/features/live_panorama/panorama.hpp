#pragma once
#include <cstdint>
#include <string>

namespace Live::Panorama {

struct TargetActorInfo {
    int32_t index = -1;
    int32_t total = 0;
    void* actor = nullptr; // CampusVirtualActorController*
    std::wstring name;
    std::wstring rawId;
};

TargetActorInfo GetTargetActor();

} // namespace Live::Panorama
