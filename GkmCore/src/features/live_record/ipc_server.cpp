/**
 * @file ipc_server.cpp
 * @brief Named-pipe JSON-RPC and push-subscription IPC adapter for LiveRecord.
 *
 * Key Mechanisms:
 * - Facade Isolation: Communicates with the recording engine exclusively through LiveRecord APIs.
 * - Reusable Transport: Delegates framing, overlapped pipe I/O, and push scheduling to record_ipc::Server.
 */

#include "features/live_record/controller.hpp"

#include "core/hook_registry.hpp"
#include "core/util/log.hpp"
#include "core/util/platform.hpp"
#include "../../../packages/recorder/common/util/utf8.hpp"
#include "recorder/ipc/server.hpp"

#include <windows.h>

#include <cstdint>
#include <memory>
#include <utility>

namespace {

constexpr bool kLog = true;

class LiveRecordServerHandler final : public record_ipc::IServerHandler {
public:
    void SetServer(record_ipc::Server* server) { server_ = server; }

    record_ipc::ServerInfo GetServerInfo() override {
        return {
            .gameDir = record::wstr_to_utf8(DllDir()),
            .pid = static_cast<int>(GetCurrentProcessId()),
        };
    }

    record_ipc::StateSnapshot GetState() override { return LiveRecord::GetRuntimeState(); }

    std::uint64_t GetStateVersion() override { return LiveRecord::GetRuntimeStateVersion(); }

    std::uint64_t GetProgressVersion() override { return LiveRecord::GetRuntimeProgressVersion(); }

    record_ipc::CatalogResult GetCatalog() override {
        record_ipc::CatalogResult result;
        if (LiveRecord::GetCatalogSnapshot(result.catalog)) {
            result.ready = true;
            result.source = "probe";
        }
        return result;
    }

    record_ipc::RpcError HandleStart(record_ipc::StartRequest request) override {
        LiveRecord::RequestStart(std::move(request.settings), request.live);
        if (server_) server_->notify_state_changed();
        return {};
    }

    record_ipc::RpcError HandleStop() override {
        LiveRecord::RequestStop();
        if (server_) server_->notify_state_changed();
        return {};
    }

private:
    record_ipc::Server* server_ = nullptr;
};

LiveRecordServerHandler handler;
std::unique_ptr<record_ipc::Server> server;

void StartServer() {
    static HANDLE singleton = CreateMutexW(nullptr, FALSE, L"Local\\gakumas-record-ipc");
    if (singleton && GetLastError() == ERROR_ALREADY_EXISTS) return;

    auto instance = std::make_unique<record_ipc::Server>(handler);
    handler.SetServer(instance.get());
    if (!instance->start()) {
        handler.SetServer(nullptr);
        log_write<kLog>(L"[ipc] record_ipc::Server failed to start\n");
        return;
    }
    server = std::move(instance);
}

AutoInit _initRecordIpc{[] { StartServer(); }};

} // namespace
