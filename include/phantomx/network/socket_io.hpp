#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#else
#include <sys/types.h>
#endif

namespace phantomx::network {

#ifdef _WIN32
using socket_t = SOCKET;
inline constexpr socket_t kInvalidSocket = INVALID_SOCKET;
#else
using socket_t = int;
inline constexpr socket_t kInvalidSocket = -1;
#endif

// Writes the whole buffer, retrying short writes and EINTR. Returns false on
// any socket error. Never raises SIGPIPE on POSIX (MSG_NOSIGNAL).
[[nodiscard]] bool send_all_bytes(socket_t s, const std::uint8_t* data, std::size_t len);

// Reads exactly len bytes, retrying short reads and EINTR. Returns false on
// EOF or any socket error. If `keep_running` is set, a receive timeout
// (EAGAIN/EWOULDBLOCK/WSAETIMEDOUT) is treated as "no data yet" and retried as
// long as *keep_running is true, allowing the caller to detect dead peers via a
// socket read timeout without hanging forever on internet drops.
[[nodiscard]] bool recv_all_bytes(socket_t s, std::uint8_t* data, std::size_t len,
                                  const std::atomic<bool>* keep_running = nullptr);

}  // namespace phantomx::network
