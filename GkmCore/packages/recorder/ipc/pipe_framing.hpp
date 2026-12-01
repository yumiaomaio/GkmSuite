#pragma once

#include <windows.h>

#include <cstdint>

#include <nlohmann/json.hpp>

namespace record_ipc {

inline constexpr wchar_t kWidePipeName[] = L"\\\\.\\pipe\\gakumas-record";
inline constexpr char kPipeName[] = "\\\\.\\pipe\\gakumas-record";
inline constexpr int kProtocolVersion = 6;
inline constexpr std::uint32_t kMaxMessageBytes = 16 * 1024 * 1024;

// Length-prefixed JSON framing over FILE_FLAG_OVERLAPPED byte-mode named pipes.
// timeoutMs > 0 bounds the operation; 0 waits indefinitely until completion or cancelEvent.
bool WriteMessage(HANDLE pipe, const nlohmann::json& message, int timeoutMs = 5000, HANDLE cancelEvent = nullptr);

bool ReadMessage(HANDLE pipe, nlohmann::json& message, int timeoutMs = 0, HANDLE cancelEvent = nullptr);

// Waits for a client connection on an overlapped server pipe; returns false on cancel/error.
bool OverlappedConnect(HANDLE pipe, HANDLE cancelEvent = nullptr);

} // namespace record_ipc
