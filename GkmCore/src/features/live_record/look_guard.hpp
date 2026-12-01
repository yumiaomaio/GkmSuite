#pragma once

#include "core/config/enums.hpp"
#include "recorder/ipc/protocol.hpp"

namespace LiveRecord {

using Config::Enums::LiveExpandMode;
using Config::Enums::LiveSweatRemove;

// Game-thread only.
class LookGuard {
public:
    bool Apply(const record_ipc::LookOptions& options);
    [[nodiscard]] bool NeedsRebuild() const { return snapshot_.needsRebuild; }
    void Restore();

private:
    struct Snapshot {
        bool valid = false;
        bool needsRebuild = false;
        LiveExpandMode expandMode = LiveExpandMode::Native;
        float supersample = 1.0f;
        LiveSweatRemove sweatLevel = LiveSweatRemove::Off;
    };

    Snapshot snapshot_;
};

} // namespace LiveRecord
