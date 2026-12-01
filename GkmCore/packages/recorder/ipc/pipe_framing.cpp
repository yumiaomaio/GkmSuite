/**
 * @file pipe_framing.cpp
 * @brief Overlapped length-prefixed JSON framing over Windows byte-mode named pipes.
 *
 * Key Mechanisms:
 * - Coalesces the 4-byte little-endian length prefix and JSON payload into a single buffer so
 *   typical messages complete in one overlapped WriteFile call.
 * - Uses per-call manual-reset events with WaitForMultipleObjects on {ioEvent, cancelEvent} and
 *   cancels plus drains pending I/O (CancelIoEx + GetOverlappedResult) before stack OVERLAPPED leaves scope.
 */
#include "recorder/ipc/pipe_framing.hpp"

#include <algorithm>
#include <chrono>
#include <limits>
#include <string>

namespace record_ipc {
namespace {

// ==================== Constants & Types ====================

using Clock = std::chrono::steady_clock;

struct ScopedEvent {
    HANDLE handle = nullptr;

    ScopedEvent() : handle(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {}
    ~ScopedEvent() {
        if (handle != nullptr) CloseHandle(handle);
    }

    ScopedEvent(const ScopedEvent&) = delete;
    ScopedEvent& operator=(const ScopedEvent&) = delete;
    ScopedEvent(ScopedEvent&&) = delete;
    ScopedEvent& operator=(ScopedEvent&&) = delete;

    [[nodiscard]] explicit operator bool() const { return handle != nullptr; }
};

// ==================== Framing Helpers ====================

bool IsCanceled(HANDLE cancelEvent) {
    return cancelEvent != nullptr && WaitForSingleObject(cancelEvent, 0) == WAIT_OBJECT_0;
}

DWORD RemainingWaitMs(bool hasDeadline, Clock::time_point deadline) {
    if (!hasDeadline) return INFINITE;
    const auto now = Clock::now();
    if (now >= deadline) return 0;
    const auto remainingMs = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
    if (remainingMs <= 0) return 0;
    // Clamp below INFINITE (0xFFFFFFFF) so finite deadlines never become infinite waits.
    return static_cast<DWORD>(
        std::min<long long>(remainingMs, static_cast<long long>(std::numeric_limits<DWORD>::max() - 1))
    );
}

bool WaitOverlappedIo(
    HANDLE pipe, OVERLAPPED& ov, HANDLE ioEvent, HANDLE cancelEvent, bool hasDeadline, Clock::time_point deadline,
    DWORD& transferred
) {
    const HANDLE handles[2] = {ioEvent, cancelEvent};
    const DWORD handleCount = cancelEvent != nullptr ? 2u : 1u;
    const DWORD waitMs = RemainingWaitMs(hasDeadline, deadline);
    const DWORD waitResult = WaitForMultipleObjects(handleCount, handles, FALSE, waitMs);
    if (waitResult == WAIT_OBJECT_0) {
        return GetOverlappedResult(pipe, &ov, &transferred, TRUE) != FALSE;
    }

    // Cancel and synchronously drain completion before the stack OVERLAPPED goes out of scope.
    CancelIoEx(pipe, &ov);
    DWORD drainBytes = 0;
    GetOverlappedResult(pipe, &ov, &drainBytes, TRUE);
    return false;
}

bool WriteAllOverlapped(
    HANDLE pipe, const void* data, std::size_t size, bool hasDeadline, Clock::time_point deadline, HANDLE cancelEvent
) {
    ScopedEvent ioEvent;
    if (!ioEvent) return false;

    const auto* bytes = static_cast<const char*>(data);
    while (size > 0) {
        if (IsCanceled(cancelEvent)) return false;
        if (hasDeadline && Clock::now() >= deadline) return false;

        ResetEvent(ioEvent.handle);
        OVERLAPPED ov{};
        ov.hEvent = ioEvent.handle;

        const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(size, std::numeric_limits<DWORD>::max()));
        DWORD written = 0;
        if (!WriteFile(pipe, bytes, chunk, &written, &ov)) {
            if (GetLastError() != ERROR_IO_PENDING) return false;
            if (!WaitOverlappedIo(pipe, ov, ioEvent.handle, cancelEvent, hasDeadline, deadline, written)) {
                return false;
            }
        }
        if (written == 0) return false;
        bytes += written;
        size -= written;
    }
    return true;
}

bool ReadAllOverlapped(
    HANDLE pipe, void* data, std::size_t size, bool hasDeadline, Clock::time_point deadline, HANDLE cancelEvent
) {
    ScopedEvent ioEvent;
    if (!ioEvent) return false;

    auto* bytes = static_cast<char*>(data);
    while (size > 0) {
        if (IsCanceled(cancelEvent)) return false;
        if (hasDeadline && Clock::now() >= deadline) return false;

        ResetEvent(ioEvent.handle);
        OVERLAPPED ov{};
        ov.hEvent = ioEvent.handle;

        const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(size, std::numeric_limits<DWORD>::max()));
        DWORD readBytes = 0;
        if (!ReadFile(pipe, bytes, chunk, &readBytes, &ov)) {
            if (GetLastError() != ERROR_IO_PENDING) return false;
            if (!WaitOverlappedIo(pipe, ov, ioEvent.handle, cancelEvent, hasDeadline, deadline, readBytes)) {
                return false;
            }
        }
        if (readBytes == 0) return false;
        bytes += readBytes;
        size -= readBytes;
    }
    return true;
}

} // namespace

// ==================== Public API ====================

bool WriteMessage(HANDLE pipe, const nlohmann::json& message, int timeoutMs, HANDLE cancelEvent) {
    if (pipe == INVALID_HANDLE_VALUE || pipe == nullptr) return false;

    std::string frame;
    try {
        const std::string payload = message.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
        if (payload.empty() || payload.size() > kMaxMessageBytes) return false;

        const auto length = static_cast<std::uint32_t>(payload.size());
        frame.resize(4 + payload.size());
        frame[0] = static_cast<char>(length & 0xFFu);
        frame[1] = static_cast<char>((length >> 8) & 0xFFu);
        frame[2] = static_cast<char>((length >> 16) & 0xFFu);
        frame[3] = static_cast<char>((length >> 24) & 0xFFu);
        std::memcpy(frame.data() + 4, payload.data(), payload.size());
    } catch (...) {
        return false;
    }

    const bool hasDeadline = timeoutMs > 0;
    const Clock::time_point deadline =
        hasDeadline ? Clock::now() + std::chrono::milliseconds(timeoutMs) : Clock::time_point::max();
    return WriteAllOverlapped(pipe, frame.data(), frame.size(), hasDeadline, deadline, cancelEvent);
}

bool ReadMessage(HANDLE pipe, nlohmann::json& message, int timeoutMs, HANDLE cancelEvent) {
    if (pipe == INVALID_HANDLE_VALUE || pipe == nullptr) return false;

    const bool hasDeadline = timeoutMs > 0;
    const Clock::time_point deadline =
        hasDeadline ? Clock::now() + std::chrono::milliseconds(timeoutMs) : Clock::time_point::max();

    unsigned char header[4] = {};
    if (!ReadAllOverlapped(pipe, header, sizeof(header), hasDeadline, deadline, cancelEvent)) {
        return false;
    }

    const std::uint32_t length = static_cast<std::uint32_t>(header[0]) | (static_cast<std::uint32_t>(header[1]) << 8) |
        (static_cast<std::uint32_t>(header[2]) << 16) | (static_cast<std::uint32_t>(header[3]) << 24);
    if (length == 0 || length > kMaxMessageBytes) return false;

    std::string text(length, '\0');
    if (!ReadAllOverlapped(pipe, text.data(), text.size(), hasDeadline, deadline, cancelEvent)) {
        return false;
    }

    try {
        message = nlohmann::json::parse(text, nullptr, false);
    } catch (...) {
        message = {};
        return false;
    }
    if (message.is_discarded() || !message.is_object()) {
        message = {};
        return false;
    }
    return true;
}

bool OverlappedConnect(HANDLE pipe, HANDLE cancelEvent) {
    if (pipe == INVALID_HANDLE_VALUE || pipe == nullptr) return false;
    if (IsCanceled(cancelEvent)) return false;

    ScopedEvent ioEvent;
    if (!ioEvent) return false;

    OVERLAPPED ov{};
    ov.hEvent = ioEvent.handle;
    if (ConnectNamedPipe(pipe, &ov)) return true;

    const DWORD err = GetLastError();
    if (err == ERROR_PIPE_CONNECTED) return true;
    if (err != ERROR_IO_PENDING) return false;

    const HANDLE handles[2] = {ioEvent.handle, cancelEvent};
    const DWORD handleCount = cancelEvent != nullptr ? 2u : 1u;
    const DWORD waitResult = WaitForMultipleObjects(handleCount, handles, FALSE, INFINITE);
    if (waitResult == WAIT_OBJECT_0) {
        DWORD dummy = 0;
        return GetOverlappedResult(pipe, &ov, &dummy, TRUE) != FALSE;
    }

    CancelIoEx(pipe, &ov);
    DWORD dummy = 0;
    GetOverlappedResult(pipe, &ov, &dummy, TRUE);
    return false;
}

} // namespace record_ipc
