#pragma once

#include <windows.h>
#include <winhttp.h>

#include <mutex>
#include <utility>

namespace WinHttpUtil {

struct WinHttpHandle {
    HINTERNET handle = nullptr;

    WinHttpHandle() = default;
    explicit WinHttpHandle(HINTERNET h) : handle(h) {}
    ~WinHttpHandle() {
        if (handle) WinHttpCloseHandle(handle);
    }

    WinHttpHandle(const WinHttpHandle&) = delete;
    WinHttpHandle& operator=(const WinHttpHandle&) = delete;
    WinHttpHandle(WinHttpHandle&& other) noexcept : handle(std::exchange(other.handle, nullptr)) {}
    WinHttpHandle& operator=(WinHttpHandle&& other) noexcept {
        if (this != &other) {
            if (handle) WinHttpCloseHandle(handle);
            handle = std::exchange(other.handle, nullptr);
        }
        return *this;
    }

    explicit operator bool() const { return handle != nullptr; }
};

struct CancelableRequest {
    std::mutex mutex;
    HINTERNET handle = nullptr;

    explicit CancelableRequest(HINTERNET h) : handle(h) {}
    ~CancelableRequest() { Close(); }

    CancelableRequest(const CancelableRequest&) = delete;
    CancelableRequest& operator=(const CancelableRequest&) = delete;

    [[nodiscard]] HINTERNET Get() {
        std::scoped_lock lock(mutex);
        return handle;
    }

    void Close() noexcept {
        HINTERNET toClose = nullptr;
        {
            std::scoped_lock lock(mutex);
            toClose = std::exchange(handle, nullptr);
        }
        if (toClose) {
            WinHttpCloseHandle(toClose);
        }
    }
};

} // namespace WinHttpUtil
