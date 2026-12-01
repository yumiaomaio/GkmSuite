/**
 * @file server.cpp
 * @brief Reusable overlapped named-pipe JSON-RPC and push-subscription server.
 *
 * Key Mechanisms:
 * - Accept loop creates FILE_FLAG_OVERLAPPED byte-mode pipes and tracks ClientSession threads for clean join on stop().
 * - Each client session runs an event-driven WaitForMultipleObjects loop over {readEvent, stopEvent_, wakeEvent}
 *   so incoming RPCs, state-change notifications, progress ticks, heartbeats, and shutdown wake immediately.
 * - Any pending overlapped ReadFile is canceled and drained via CancelIoEx + GetOverlappedResult before exit.
 */
#include "recorder/ipc/server.hpp"

#include <sddl.h>

#include <algorithm>
#include <chrono>
#include <limits>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace record_ipc {
namespace {

// ==================== Constants & Helpers ====================

using Clock = std::chrono::steady_clock;
using nlohmann::json;

std::mutex gPendingPipesMutex;

std::unordered_map<const Server*, HANDLE>& PendingFirstPipes() {
    static std::unordered_map<const Server*, HANDLE> map;
    return map;
}

DWORD MaxPipeInstances(const ServerConfig& config) {
    return static_cast<DWORD>(std::clamp(config.maxConnections + 1, 1, PIPE_UNLIMITED_INSTANCES));
}

// Allow medium-integrity interactive clients so a non-elevated frontend can talk to an elevated game.
constexpr wchar_t kPipeSddl[] = L"D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;IU)S:(ML;;NW;;;ME)";
// Fallback DACL when the server process itself runs below medium integrity and cannot set ML=ME.
constexpr wchar_t kPipeDaclOnlySddl[] = L"D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;IU)";

struct PipeSecurityAttributes {
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    SECURITY_ATTRIBUTES attributes{sizeof(SECURITY_ATTRIBUTES), nullptr, FALSE};

    explicit PipeSecurityAttributes(const wchar_t* sddl) {
        if (ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &descriptor, nullptr)) {
            attributes.lpSecurityDescriptor = descriptor;
        }
    }

    ~PipeSecurityAttributes() {
        if (descriptor != nullptr) LocalFree(descriptor);
    }

    PipeSecurityAttributes(const PipeSecurityAttributes&) = delete;
    PipeSecurityAttributes& operator=(const PipeSecurityAttributes&) = delete;

    [[nodiscard]] LPSECURITY_ATTRIBUTES get() {
        return descriptor != nullptr ? &attributes : nullptr;
    }
};

HANDLE CreateServerPipe(const ServerConfig& config, bool firstInstance) {
    const DWORD openMode = PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED |
        (firstInstance && config.singleInstanceOnly ? FILE_FLAG_FIRST_PIPE_INSTANCE : 0);
    const DWORD pipeMode = PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS;
    const DWORD maxInstances = MaxPipeInstances(config);

    PipeSecurityAttributes security(kPipeSddl);
    HANDLE pipe = CreateNamedPipeW(
        config.pipeName.c_str(), openMode, pipeMode, maxInstances, 64 * 1024, 64 * 1024, 0, security.get()
    );
    if (pipe == INVALID_HANDLE_VALUE && GetLastError() == ERROR_PRIVILEGE_NOT_HELD) {
        PipeSecurityAttributes fallbackSecurity(kPipeDaclOnlySddl);
        pipe = CreateNamedPipeW(
            config.pipeName.c_str(), openMode, pipeMode, maxInstances, 64 * 1024, 64 * 1024, 0, fallbackSecurity.get()
        );
    }
    return pipe;
}

struct ScopedEvent {
    HANDLE handle = nullptr;

    explicit ScopedEvent(bool manualReset)
        : handle(CreateEventW(nullptr, manualReset ? TRUE : FALSE, FALSE, nullptr)) {}
    ~ScopedEvent() {
        if (handle != nullptr) CloseHandle(handle);
    }

    ScopedEvent(const ScopedEvent&) = delete;
    ScopedEvent& operator=(const ScopedEvent&) = delete;
    ScopedEvent(ScopedEvent&&) = delete;
    ScopedEvent& operator=(ScopedEvent&&) = delete;

    [[nodiscard]] explicit operator bool() const { return handle != nullptr; }
};

DWORD RemainingWaitMs(bool hasDeadline, Clock::time_point deadline) {
    if (!hasDeadline) return INFINITE;
    const auto now = Clock::now();
    if (now >= deadline) return 0;
    const auto remainingMs = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
    if (remainingMs <= 0) return 0;
    return static_cast<DWORD>(std::min<long long>(remainingMs, std::numeric_limits<DWORD>::max() - 1));
}

bool ReadBodyOverlapped(HANDLE pipe, void* data, std::size_t size, int timeoutMs, HANDLE cancelEvent) {
    ScopedEvent ioEvent(true);
    if (!ioEvent) return false;

    const bool hasDeadline = timeoutMs > 0;
    const Clock::time_point deadline =
        hasDeadline ? Clock::now() + std::chrono::milliseconds(timeoutMs) : Clock::time_point::max();

    auto* bytes = static_cast<char*>(data);
    while (size > 0) {
        if (cancelEvent != nullptr && WaitForSingleObject(cancelEvent, 0) == WAIT_OBJECT_0) {
            return false;
        }
        if (hasDeadline && Clock::now() >= deadline) return false;

        ResetEvent(ioEvent.handle);
        OVERLAPPED ov{};
        ov.hEvent = ioEvent.handle;

        const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(size, std::numeric_limits<DWORD>::max()));
        DWORD readBytes = 0;
        if (!ReadFile(pipe, bytes, chunk, &readBytes, &ov)) {
            if (GetLastError() != ERROR_IO_PENDING) return false;
            const HANDLE handles[2] = {ioEvent.handle, cancelEvent};
            const DWORD handleCount = cancelEvent != nullptr ? 2u : 1u;
            const DWORD waitMs = RemainingWaitMs(hasDeadline, deadline);
            if (WaitForMultipleObjects(handleCount, handles, FALSE, waitMs) != WAIT_OBJECT_0) {
                CancelIoEx(pipe, &ov);
                DWORD drainBytes = 0;
                GetOverlappedResult(pipe, &ov, &drainBytes, TRUE);
                return false;
            }
            if (!GetOverlappedResult(pipe, &ov, &readBytes, TRUE)) return false;
        }
        if (readBytes == 0) return false;
        bytes += readBytes;
        size -= readBytes;
    }
    return true;
}

json ExtractId(const json& request) {
    if (!request.is_object()) return nullptr;
    const auto it = request.find("id");
    return it != request.end() ? *it : json(nullptr);
}

std::string_view MethodView(const json& request) {
    if (!request.is_object()) return {};
    const auto it = request.find("method");
    if (it == request.end() || !it->is_string()) return {};
    return it->get_ref<const std::string&>();
}

json MakeErrorResponse(const json& id, std::string code, std::string message) {
    return json{
        {"type", "response"},
        {"id", id},
        {"error", ToJson(RpcError{std::move(code), std::move(message)})},
    };
}

// -------------------- Request Dispatch --------------------

json DispatchRequest(
    IServerHandler& handler, const ServerConfig& config, const json& request, std::uint64_t currentSeq,
    int& pendingSubscribeMs, bool& pendingUnsubscribe
) {
    json response{{"type", "response"}, {"id", nullptr}};

    try {
        response["id"] = ExtractId(request);
        if (!request.is_object()) {
            response["error"] = ToJson(RpcError{"badRequest", "request must be an object"});
            return response;
        }
        const auto methodIt = request.find("method");
        if (methodIt == request.end() || !methodIt->is_string()) {
            response["error"] = ToJson(RpcError{"badRequest", "method must be a string"});
            return response;
        }
        const std::string_view method = methodIt->get_ref<const std::string&>();

        if (method == "hello") {
            const ServerInfo info = handler.GetServerInfo();
            response["result"] = ToJson(
                HelloResult{
                    kProtocolVersion,
                    {"push"},
                    info.gameDir,
                    info.pid,
                    handler.GetState(),
                }
            );
        } else if (method == "catalog") {
            response["result"] = ToJson(handler.GetCatalog());
        } else if (method == "state") {
            response["result"] = ToJson(handler.GetState());
        } else if (method == "start") {
            const auto paramsIt = request.find("params");
            const json params = paramsIt != request.end() ? *paramsIt : json::object();
            StartRequest startReq;
            std::string parseError;
            if (!FromJson(params, startReq, parseError)) {
                response["error"] = ToJson(RpcError{"badRequest", std::move(parseError)});
            } else if (const RpcError err = handler.HandleStart(std::move(startReq)); !err.ok()) {
                response["error"] = ToJson(err);
            } else {
                response["result"] = {{"queued", true}};
            }
        } else if (method == "stop") {
            if (const RpcError err = handler.HandleStop(); !err.ok()) {
                response["error"] = ToJson(err);
            } else {
                response["result"] = {{"queued", true}};
            }
        } else if (method == "ping") {
            response["result"] = {{"ok", true}};
        } else if (method == "subscribe") {
            const auto paramsIt = request.find("params");
            if (paramsIt != request.end() && !paramsIt->is_object()) {
                response["error"] = ToJson(RpcError{"badRequest", "params must be an object"});
                return response;
            }
            const json params = paramsIt != request.end() ? *paramsIt : json::object();
            const auto eventsIt = params.find("events");
            if (eventsIt != params.end() && !eventsIt->is_array()) {
                response["error"] = ToJson(RpcError{"badRequest", "events must be an array"});
                return response;
            }
            bool requestedState = eventsIt == params.end();
            if (eventsIt != params.end()) {
                for (const json& event: *eventsIt) {
                    if (event.is_string() && event.get_ref<const std::string&>() == "state") {
                        requestedState = true;
                    }
                }
            }
            if (!requestedState) {
                response["error"] = ToJson(RpcError{"badRequest", "unsupported event set"});
                return response;
            }

            int requestedInterval = config.defaultIntervalMs;
            if (const auto intervalIt = params.find("intervalMs"); intervalIt != params.end()) {
                if (!intervalIt->is_number_integer()) {
                    response["error"] = ToJson(RpcError{"badRequest", "intervalMs must be an integer"});
                    return response;
                }
                requestedInterval = intervalIt->get<int>();
            }
            pendingSubscribeMs = std::clamp(requestedInterval, config.minIntervalMs, config.maxIntervalMs);
            response["result"] = {
                {"subscribed", true},
                {"seq", currentSeq},
                {"intervalMs", pendingSubscribeMs},
            };
        } else if (method == "unsubscribe") {
            pendingUnsubscribe = true;
            response["result"] = {{"subscribed", false}};
        } else {
            response["error"] = ToJson(RpcError{"unknownMethod", "unknown method"});
        }
    } catch (const std::exception& err) {
        response["error"] = ToJson(RpcError{"internalError", err.what()});
    } catch (...) {
        response["error"] = ToJson(RpcError{"internalError", "unknown error"});
    }
    return response;
}

} // namespace

// ==================== ClientSession ====================

struct Server::ClientSession {
    HANDLE pipe = INVALID_HANDLE_VALUE;
    HANDLE wakeEvent = nullptr;
    std::atomic<bool> finished{false};
    std::thread thread;

    ClientSession() = default;
    ~ClientSession() {
        if (wakeEvent != nullptr) CloseHandle(wakeEvent);
        if (pipe != INVALID_HANDLE_VALUE) CloseHandle(pipe);
    }

    ClientSession(const ClientSession&) = delete;
    ClientSession& operator=(const ClientSession&) = delete;
    ClientSession(ClientSession&&) = delete;
    ClientSession& operator=(ClientSession&&) = delete;
};

// ==================== Public API ====================

Server::Server(IServerHandler& handler, ServerConfig config) : handler_(handler), config_(std::move(config)) {}

Server::~Server() {
    stop();
}

bool Server::start() {
    if (running_.load(std::memory_order_acquire)) return false;
    if (acceptThread_.joinable()) acceptThread_.join();

    HANDLE stopEv = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (stopEv == nullptr) return false;
    HANDLE notifyEv = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (notifyEv == nullptr) {
        CloseHandle(stopEv);
        return false;
    }

    // Create the listening pipe synchronously so Connect/CreateFileW never races start().
    HANDLE firstPipe = CreateServerPipe(config_, true);
    if (firstPipe == INVALID_HANDLE_VALUE) {
        CloseHandle(notifyEv);
        CloseHandle(stopEv);
        return false;
    }

    {
        std::scoped_lock lock(gPendingPipesMutex);
        PendingFirstPipes()[this] = firstPipe;
    }

    stopEvent_ = stopEv;
    notifyEvent_ = notifyEv;
    running_.store(true, std::memory_order_release);
    acceptThread_ = std::thread(&Server::accept_loop, this);
    return true;
}

void Server::stop() {
    running_.store(false, std::memory_order_release);
    if (stopEvent_ != nullptr) SetEvent(stopEvent_);
    if (acceptThread_.joinable()) acceptThread_.join();

    {
        std::scoped_lock lock(gPendingPipesMutex);
        auto& pending = PendingFirstPipes();
        if (const auto it = pending.find(this); it != pending.end()) {
            if (it->second != INVALID_HANDLE_VALUE) CloseHandle(it->second);
            pending.erase(it);
        }
    }

    std::vector<std::shared_ptr<ClientSession>> sessions;
    {
        std::scoped_lock lock(clientsMutex_);
        sessions.swap(clients_);
    }
    for (const auto& session: sessions) {
        if (session && session->thread.joinable()) session->thread.join();
    }

    if (stopEvent_ != nullptr) {
        CloseHandle(stopEvent_);
        stopEvent_ = nullptr;
    }
    if (notifyEvent_ != nullptr) {
        CloseHandle(notifyEvent_);
        notifyEvent_ = nullptr;
    }
}

void Server::notify_state_changed() {
    if (notifyEvent_ != nullptr) SetEvent(notifyEvent_);
    std::scoped_lock lock(clientsMutex_);
    for (const auto& session: clients_) {
        if (session && !session->finished.load(std::memory_order_acquire) && session->wakeEvent != nullptr) {
            SetEvent(session->wakeEvent);
        }
    }
}

bool Server::running() const {
    return running_.load(std::memory_order_acquire);
}

// ==================== Private Implementation ====================

void Server::reap_finished_locked() {
    std::erase_if(clients_, [](const std::shared_ptr<ClientSession>& session) {
        if (!session || !session->finished.load(std::memory_order_acquire)) return false;
        if (session->thread.joinable()) session->thread.join();
        return true;
    });
}

bool Server::try_acquire_subscriber() {
    int current = activeSubscriptions_.load(std::memory_order_acquire);
    while (current < config_.maxSubscribers) {
        if (activeSubscriptions_.compare_exchange_weak(
                current, current + 1, std::memory_order_acq_rel, std::memory_order_acquire
            )) {
            return true;
        }
    }
    return false;
}

void Server::accept_loop() {
    HANDLE pendingFirstPipe = INVALID_HANDLE_VALUE;
    {
        std::scoped_lock lock(gPendingPipesMutex);
        auto& pending = PendingFirstPipes();
        if (const auto it = pending.find(this); it != pending.end()) {
            pendingFirstPipe = it->second;
            pending.erase(it);
        }
    }

    bool firstInstance = pendingFirstPipe == INVALID_HANDLE_VALUE;

    while (running_.load(std::memory_order_acquire)) {
        {
            std::scoped_lock lock(clientsMutex_);
            reap_finished_locked();
        }

        if (activeConnections_.load(std::memory_order_acquire) >= config_.maxConnections) {
            WaitForSingleObject(stopEvent_, 50);
            continue;
        }

        HANDLE pipe;
        if (pendingFirstPipe != INVALID_HANDLE_VALUE) {
            pipe = pendingFirstPipe;
            pendingFirstPipe = INVALID_HANDLE_VALUE;
        } else {
            pipe = CreateServerPipe(config_, firstInstance);
            if (pipe == INVALID_HANDLE_VALUE) {
                WaitForSingleObject(stopEvent_, 200);
                continue;
            }
            firstInstance = false;
        }

        if (!OverlappedConnect(pipe, stopEvent_)) {
            CloseHandle(pipe);
            continue;
        }
        if (!running_.load(std::memory_order_acquire)) {
            DisconnectNamedPipe(pipe);
            CloseHandle(pipe);
            break;
        }

        auto session = std::make_shared<ClientSession>();
        session->pipe = pipe;
        session->wakeEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (session->wakeEvent == nullptr) {
            DisconnectNamedPipe(pipe);
            CloseHandle(pipe);
            session->pipe = INVALID_HANDLE_VALUE;
            continue;
        }

        activeConnections_.fetch_add(1, std::memory_order_acq_rel);
        std::scoped_lock lock(clientsMutex_);
        reap_finished_locked();
        clients_.push_back(session);
        session->thread = std::thread(&Server::handle_client, this, session);
    }
}

void Server::handle_client(std::shared_ptr<ClientSession> session) {
    const HANDLE pipe = session->pipe;
    ScopedEvent readEvent(true);

    bool subscribed = false;
    OVERLAPPED readOv{};
    bool readPending = false;

    auto cancelPendingRead = [&] {
        if (!readPending) return;
        CancelIoEx(pipe, &readOv);
        DWORD drainBytes = 0;
        GetOverlappedResult(pipe, &readOv, &drainBytes, TRUE);
        readPending = false;
    };

    if (readEvent) {
        int intervalMs = config_.defaultIntervalMs;
        std::uint64_t seq = 0;
        std::uint64_t lastStateVersion = std::numeric_limits<std::uint64_t>::max();
        std::uint64_t lastProgressVersion = std::numeric_limits<std::uint64_t>::max();
        StateSnapshot lastState{};
        auto lastProgress = Clock::now() - std::chrono::hours(1);
        auto lastSent = Clock::now();
        bool firstPush = true;

        unsigned char headerBuf[4] = {};
        std::size_t headerRead = 0;
        auto partialHeaderDeadline = Clock::time_point::max();

        while (running_.load(std::memory_order_acquire)) {
            bool disconnected = false;
            while (!readPending && headerRead < 4) {
                ResetEvent(readEvent.handle);
                readOv = {};
                readOv.hEvent = readEvent.handle;

                DWORD bytesRead = 0;
                const DWORD remaining = static_cast<DWORD>(4 - headerRead);
                if (ReadFile(pipe, headerBuf + headerRead, remaining, &bytesRead, &readOv)) {
                    if (bytesRead == 0) {
                        disconnected = true;
                        break;
                    }
                    if (headerRead == 0 && bytesRead < 4) {
                        partialHeaderDeadline = Clock::now() + std::chrono::milliseconds(config_.readTimeoutMs);
                    }
                    headerRead += bytesRead;
                } else if (GetLastError() == ERROR_IO_PENDING) {
                    readPending = true;
                } else {
                    disconnected = true;
                    break;
                }
            }
            if (disconnected) break;

            if (headerRead == 4) {
                const std::uint32_t length = static_cast<std::uint32_t>(headerBuf[0]) |
                    (static_cast<std::uint32_t>(headerBuf[1]) << 8) | (static_cast<std::uint32_t>(headerBuf[2]) << 16) |
                    (static_cast<std::uint32_t>(headerBuf[3]) << 24);
                if (length == 0 || length > kMaxMessageBytes) break;

                std::string text(length, '\0');
                if (!ReadBodyOverlapped(pipe, text.data(), text.size(), config_.readTimeoutMs, stopEvent_)) {
                    break;
                }
                headerRead = 0;
                partialHeaderDeadline = Clock::time_point::max();

                json request;
                try {
                    request = json::parse(text, nullptr, false);
                } catch (...) {
                    break;
                }
                if (request.is_discarded() || !request.is_object()) break;

                bool slotAcquired = false;
                try {
                    if (MethodView(request) == "subscribe" && !subscribed) {
                        if (!try_acquire_subscriber()) {
                            const json err =
                                MakeErrorResponse(ExtractId(request), "tooManySubscribers", "too many subscribers");
                            if (!WriteMessage(pipe, err, config_.writeTimeoutMs, stopEvent_)) break;
                            continue;
                        }
                        slotAcquired = true;
                    }

                    int pendingSubscribeMs = -1;
                    bool pendingUnsubscribe = false;
                    const json response =
                        DispatchRequest(handler_, config_, request, seq, pendingSubscribeMs, pendingUnsubscribe);
                    if (!WriteMessage(pipe, response, config_.writeTimeoutMs, stopEvent_)) {
                        if (slotAcquired) activeSubscriptions_.fetch_sub(1, std::memory_order_acq_rel);
                        break;
                    }

                    if (slotAcquired && pendingSubscribeMs <= 0) {
                        activeSubscriptions_.fetch_sub(1, std::memory_order_acq_rel);
                    }
                    if (pendingUnsubscribe && subscribed) {
                        subscribed = false;
                        activeSubscriptions_.fetch_sub(1, std::memory_order_acq_rel);
                    }
                    if (pendingSubscribeMs > 0) {
                        subscribed = true;
                        intervalMs = pendingSubscribeMs;
                        firstPush = true;
                        lastStateVersion = std::numeric_limits<std::uint64_t>::max();
                        lastProgressVersion = std::numeric_limits<std::uint64_t>::max();
                    }
                } catch (...) {
                    if (slotAcquired) activeSubscriptions_.fetch_sub(1, std::memory_order_acq_rel);
                    break;
                }
                continue;
            }

            if (subscribed) {
                const auto now = Clock::now();
                const std::uint64_t stateVersion = handler_.GetStateVersion();
                const std::uint64_t progressVersion = handler_.GetProgressVersion();

                if (firstPush || stateVersion != lastStateVersion) {
                    lastStateVersion = stateVersion;
                    lastProgressVersion = progressVersion;
                    lastState = handler_.GetState();
                    const json event = {
                        {"type", "event"},
                        {"event", "state"},
                        {"seq", ++seq},
                        {"state", ToJson(lastState)},
                    };
                    if (!WriteMessage(pipe, event, config_.writeTimeoutMs, stopEvent_)) break;
                    lastProgress = now;
                    lastSent = now;
                    firstPush = false;
                } else if (
                    (lastState.recording || lastState.pending) &&
                    now - lastProgress >= std::chrono::milliseconds(intervalMs)
                ) {
                    if (progressVersion != lastProgressVersion) {
                        lastProgressVersion = progressVersion;
                        lastState = handler_.GetState();
                    }
                    const json event = {
                        {"type", "event"},
                        {"event", "progress"},
                        {"seq", ++seq},
                        {"progress", ToJson(ProgressFromState(lastState))},
                    };
                    if (!WriteMessage(pipe, event, config_.writeTimeoutMs, stopEvent_)) break;
                    lastProgress = now;
                    lastSent = now;
                } else if (now - lastSent >= std::chrono::milliseconds(config_.heartbeatMs)) {
                    const auto ts = std::chrono::duration_cast<std::chrono::milliseconds>(
                                        std::chrono::system_clock::now().time_since_epoch()
                    )
                                        .count();
                    const json heartbeat = {
                        {"type", "event"},
                        {"event", "heartbeat"},
                        {"seq", ++seq},
                        {"ts", ts},
                    };
                    if (!WriteMessage(pipe, heartbeat, config_.writeTimeoutMs, stopEvent_)) break;
                    lastSent = now;
                }
            }

            bool hasDeadline = false;
            auto nextDeadline = Clock::time_point::max();
            if (headerRead > 0 && headerRead < 4) {
                hasDeadline = true;
                nextDeadline = std::min(nextDeadline, partialHeaderDeadline);
            }
            if (subscribed) {
                hasDeadline = true;
                nextDeadline = std::min(nextDeadline, lastSent + std::chrono::milliseconds(config_.heartbeatMs));
                if (lastState.recording || lastState.pending) {
                    nextDeadline = std::min(nextDeadline, lastProgress + std::chrono::milliseconds(intervalMs));
                }
            }

            const HANDLE handles[3] = {readEvent.handle, stopEvent_, session->wakeEvent};
            const DWORD handleCount = subscribed ? 3u : 2u;
            const DWORD waitMs = RemainingWaitMs(hasDeadline, nextDeadline);
            const DWORD waitResult = WaitForMultipleObjects(handleCount, handles, FALSE, waitMs);

            if (waitResult == WAIT_OBJECT_0) {
                readPending = false;
                DWORD bytesRead = 0;
                if (!GetOverlappedResult(pipe, &readOv, &bytesRead, FALSE) || bytesRead == 0) break;
                if (headerRead == 0 && bytesRead < 4) {
                    partialHeaderDeadline = Clock::now() + std::chrono::milliseconds(config_.readTimeoutMs);
                }
                headerRead += bytesRead;
            } else if (waitResult == WAIT_OBJECT_0 + 2) {
                continue;
            } else if (waitResult == WAIT_TIMEOUT) {
                if (headerRead > 0 && headerRead < 4 && Clock::now() >= partialHeaderDeadline) {
                    break;
                }
            } else {
                break;
            }
        }
    }

    cancelPendingRead();
    DisconnectNamedPipe(pipe);
    CloseHandle(pipe);
    session->pipe = INVALID_HANDLE_VALUE;
    if (subscribed) activeSubscriptions_.fetch_sub(1, std::memory_order_acq_rel);
    activeConnections_.fetch_sub(1, std::memory_order_acq_rel);
    session->finished.store(true, std::memory_order_release);
}

} // namespace record_ipc
