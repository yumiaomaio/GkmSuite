#pragma once

#include "recorder/ipc/pipe_framing.hpp"
#include "recorder/ipc/protocol.hpp"

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace record_ipc {

struct ServerInfo {
    std::string gameDir;
    int pid = 0;
};

class IServerHandler {
public:
    virtual ~IServerHandler() = default;
    virtual ServerInfo GetServerInfo() = 0;
    virtual StateSnapshot GetState() = 0;
    virtual std::uint64_t GetStateVersion() = 0;
    virtual std::uint64_t GetProgressVersion() = 0;
    virtual CatalogResult GetCatalog() = 0;
    virtual RpcError HandleStart(StartRequest request) = 0;
    virtual RpcError HandleStop() = 0;
};

struct ServerConfig {
    std::wstring pipeName = kWidePipeName;
    int maxConnections = 8;
    int maxSubscribers = 8;
    int readTimeoutMs = 5000;
    int writeTimeoutMs = 5000;
    int heartbeatMs = 5000;
    int minIntervalMs = 20;
    int maxIntervalMs = 5000;
    int defaultIntervalMs = 250;
    bool singleInstanceOnly = true;
};

// Reusable overlapped named-pipe JSON-RPC & push-subscription server shared by the hook and mock.
class Server {
public:
    explicit Server(IServerHandler& handler, ServerConfig config = {});
    ~Server();

    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;

    bool start();
    void stop();
    // Wakes subscribed client loops immediately to push updated state.
    void notify_state_changed();
    [[nodiscard]] bool running() const;

private:
    struct ClientSession;

    void accept_loop();
    void handle_client(std::shared_ptr<ClientSession> session);
    void reap_finished_locked();
    bool try_acquire_subscriber();

    IServerHandler& handler_;
    ServerConfig config_;

    std::atomic<bool> running_{false};
    std::atomic<int> activeConnections_{0};
    std::atomic<int> activeSubscriptions_{0};
    HANDLE stopEvent_ = nullptr;
    HANDLE notifyEvent_ = nullptr;
    std::thread acceptThread_;

    std::mutex clientsMutex_;
    std::vector<std::shared_ptr<ClientSession>> clients_;
};

} // namespace record_ipc
