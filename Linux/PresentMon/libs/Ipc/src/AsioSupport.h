// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <asio/local/seq_packet_protocol.hpp>

#include <sys/socket.h>

#include <cstdint>
#include <optional>
#include <string>

namespace pmon::lin::ipc::detail {
/// The only socket type IPC uses: its sends add MSG_NOSIGNAL (stream_descriptor would use write(2) without it).
using SeqPacket = asio::local::seq_packet_protocol;

/// Endpoint for an abstract spec `@name` (leading NUL, no filesystem node); empty for a malformed spec.
[[nodiscard]] std::optional<SeqPacket::endpoint> AbstractEndpoint(const std::string& spec);

/// New close-on-exec AF_UNIX seqpacket socket fd, or -1 with errno set; `extraFlags` adds SOCK_* type flags. An
/// exec'd child must not inherit IPC fds (the peer would never see EOF and a listener name would outlive its
/// process), and Asio's own open does not set close-on-exec.
[[nodiscard]] int OpenCloseOnExecSocket(int extraFlags);

/// SO_PEERCRED of a connected socket fd; empty when getsockopt fails (errno preserved).
[[nodiscard]] std::optional<ucred> PeerCredentials(int fd);

/// Fills a fresh random 64-bit value (getrandom, falling back to time and pid mixing).
[[nodiscard]] uint64_t RandomU64();
} // namespace pmon::lin::ipc::detail
