// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "AsioSupport.h"

#include <CommonUtilities/MonotonicClock.h>

#include <sys/random.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>


namespace pmon::lin::ipc::detail {
using namespace util;

std::optional<SeqPacket::endpoint> AbstractEndpoint(const std::string& spec)
{
	// sun_path holds the leading NUL plus the name.
	if (spec.size() < 2 || spec.front() != '@' || spec.size() > sizeof(sockaddr_un::sun_path)) {
		return std::nullopt;
	}
	std::string path(1, '\0');
	path += spec.substr(1);
	return SeqPacket::endpoint(path);
}

int OpenCloseOnExecSocket(const int extraFlags) { return ::socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | extraFlags, 0); }

std::optional<ucred> PeerCredentials(const int fd)
{
	ucred peer{};
	socklen_t length = sizeof(peer);
	if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &length) != 0) {
		return std::nullopt;
	}
	return peer;
}

uint64_t RandomU64()
{
	uint64_t value = 0;
	if (getrandom(&value, sizeof(value), GRND_NONBLOCK) == (ssize_t)sizeof(value) && value != 0) {
		return value;
	}
	// Entropy pool not ready (early boot): uniqueness only matters among processes alive at the same time.
	return ((uint64_t)MonotonicNowNs() * 0x9E3779B97F4A7C15ull) ^ ((uint64_t)getpid() << 32) ^ 1u;
}
} // namespace pmon::lin::ipc::detail
