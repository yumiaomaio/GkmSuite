#pragma once

namespace LiveRecord {

class InternalDeviceCreationScope {
public:
    InternalDeviceCreationScope();
    ~InternalDeviceCreationScope();

    InternalDeviceCreationScope(const InternalDeviceCreationScope&) = delete;
    InternalDeviceCreationScope& operator=(const InternalDeviceCreationScope&) = delete;
};

// 8-byte binary DXGI adapter LUID, or nullptr if unseen.
const char* GetGameAdapterLuid();

} // namespace LiveRecord
