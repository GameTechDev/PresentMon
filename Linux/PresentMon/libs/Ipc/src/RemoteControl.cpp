// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Ipc/RemoteControl.h>

#include <Ipc/PacketCodec.h>

#include "AsioSupport.h"

#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <format>
#include <fstream>
#include <string>
#include <vector>

namespace pmon::lin::ipc {
namespace {
/// Pid encoded in a remote control spec (`@pmon/remote/<pid>/<salt>`), or 0.
[[nodiscard]] pid_t SpecPid_(const std::string& spec)
{
	try {
		return (pid_t)std::stol(RemoteControlSpecPidText(spec));
	} catch (const std::exception&) {
		return 0;
	}
}

/// Waits up to `timeoutMs` for `fd` to become readable; false on timeout.
[[nodiscard]] bool WaitReadable_(const int fd, const int timeoutMs)
{
	pollfd entry{.fd = fd, .events = POLLIN, .revents = 0};
	while (true) {
		const int ready = poll(&entry, 1, timeoutMs);
		if (ready < 0 && errno == EINTR) {
			continue;
		}
		return ready > 0;
	}
}
} // namespace

std::vector<std::string> DiscoverRemoteControlEndpoints()
{
	std::vector<std::string> specs;
	std::ifstream table("/proc/net/unix");
	std::string line;
	std::getline(table, line);
	while (std::getline(table, line)) {
		// Num RefCount Protocol Flags Type St Inode Path; abstract names print with a leading '@'.
		const std::size_t at = line.find('@');
		if (at == std::string::npos) {
			continue;
		}
		const std::string spec = line.substr(at);
		const pid_t pid = SpecPid_(spec);
		if (pid <= 0 || (kill(pid, 0) != 0 && errno != EPERM)) {
			continue;
		}
		if (std::ranges::find(specs, spec) == specs.end()) {
			specs.push_back(spec);
		}
	}
	return specs;
}

std::string RemoteControlSpecPidText(const std::string& spec)
{
	const std::string prefix = std::string("@") + kRemoteControlSocketPrefix;
	if (!spec.starts_with(prefix)) {
		return {};
	}
	const std::string rest = spec.substr(prefix.size());
	return rest.substr(0, rest.find('/'));
}

RemoteControlClient::RemoteControlClient(const std::string& socketSpec, const int timeoutMs)
	: spec_(socketSpec)
{
	if (spec_.size() < 2 || spec_.front() != '@') {
		throw RemoteControlError(
			std::format("remote control endpoint '{}' is not an abstract socket spec (@...)", spec_));
	}
	const auto endpoint = detail::AbstractEndpoint(spec_);
	if (!endpoint) {
		throw RemoteControlError(std::format("remote control endpoint {} is too long", spec_));
	}
	fd_ = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
	if (fd_ < 0) {
		throw RemoteControlError(
			std::format("remote control endpoint {}: socket failed: {}", spec_, std::strerror(errno)));
	}
	try {
		if (connect(fd_, reinterpret_cast<const sockaddr*>(endpoint->data()), (socklen_t)endpoint->size()) != 0) {
			const int err = errno;
			throw RemoteControlError(std::format("remote control endpoint {}: connect failed: {} (is presentmon "
												 "running with --enable-snapshot or --agent-mode?)",
												 spec_, std::strerror(err)));
		}
		const Hello hello{.channel = ChannelKind::RemoteControl,
						  .api = GraphicsApi::Unknown,
						  .pid = (uint32_t)getpid(),
						  .forkGeneration = 0,
						  .frameworkInstanceId = 0,
						  .build = LocalBuildIdentity()};
		const std::vector<std::byte> bytes = EncodePacketToVector(
			PacketHeader{
				.channel = ChannelKind::Connection, .messageType = (uint16_t)TransportMessage::Hello, .sequence = 0},
			hello);
		if (send(fd_, bytes.data(), bytes.size(), MSG_NOSIGNAL) != (ssize_t)bytes.size()) {
			throw RemoteControlError(
				std::format("remote control endpoint {}: sending Hello failed: {}", spec_, std::strerror(errno)));
		}
		if (!WaitReadable_(fd_, timeoutMs)) {
			throw RemoteControlError(
				std::format("remote control endpoint {}: no Welcome within {} ms", spec_, timeoutMs));
		}
		std::vector<std::byte> answer(MaxDatagramBytes(ChannelKind::Connection));
		const ssize_t n = recv(fd_, answer.data(), answer.size(), 0);
		if (n <= 0) {
			throw RemoteControlError(std::format("remote control endpoint {}: closed before Welcome", spec_));
		}
		Welcome welcome{};
		try {
			PacketReader reader(std::span<const std::byte>(answer.data(), (std::size_t)n));
			(void)reader.Read<PacketHeader>();
			welcome = reader.Read<Welcome>();
		} catch (const DecodeError& e) {
			throw RemoteControlError(
				std::format("remote control endpoint {}: Welcome does not decode: {}", spec_, e.what()));
		}
		if (welcome.status != WelcomeStatus::Accepted) {
			throw RemoteControlError(std::format(
				"remote control endpoint {} rejected this client: {} (recorder build '{}', this build '{}')", spec_,
				WelcomeStatusToken(welcome.status), welcome.recorderBuild.label.Str(), hello.build.label.Str()));
		}
	} catch (...) {
		close(fd_);
		fd_ = -1;
		throw;
	}
	sequence_ = 1;
}

RemoteControlClient::~RemoteControlClient()
{
	if (fd_ >= 0) {
		close(fd_);
	}
}

void RemoteControlClient::Send(const RemoteControlRequest& request)
{
	const std::vector<std::byte> bytes = EncodePacketToVector(PacketHeader{.channel = ChannelKind::RemoteControl,
																		   .messageType = kRemoteControlRequest,
																		   .sequence = sequence_++},
															  request);
	if (send(fd_, bytes.data(), bytes.size(), MSG_NOSIGNAL) != (ssize_t)bytes.size()) {
		throw RemoteControlError(
			std::format("remote control endpoint {}: sending the request failed: {}", spec_, std::strerror(errno)));
	}
}

std::optional<RemoteControlResponseChunk> RemoteControlClient::Receive(const int timeoutMs)
{
	if (!WaitReadable_(fd_, timeoutMs)) {
		return std::nullopt;
	}
	std::vector<std::byte> bytes(MaxDatagramBytes(ChannelKind::RemoteControl));
	const ssize_t n = recv(fd_, bytes.data(), bytes.size(), 0);
	if (n == 0) {
		throw RemoteControlError(std::format("remote control endpoint {} closed the connection", spec_));
	}
	if (n < 0) {
		throw RemoteControlError(
			std::format("remote control endpoint {}: receive failed: {}", spec_, std::strerror(errno)));
	}
	try {
		PacketReader reader(std::span<const std::byte>(bytes.data(), (std::size_t)n));
		const PacketHeader header = reader.Read<PacketHeader>();
		if (header.channel == ChannelKind::RemoteControl && header.messageType == kRemoteControlResponseChunk) {
			return reader.Read<RemoteControlResponseChunk>();
		}
		throw RemoteControlError(
			std::format("remote control endpoint {} sent an unexpected record (channel {}, type 0x{:04x})", spec_,
						ChannelKindToken(header.channel), header.messageType));
	} catch (const DecodeError& e) {
		throw RemoteControlError(
			std::format("remote control endpoint {} sent a record that does not decode: {}", spec_, e.what()));
	}
}

std::string RemoteControlClient::RequestDocument(const RemoteControlRequest& request, const int timeoutMs)
{
	Send(request);
	std::string document;
	uint32_t expected = 0;
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
	while (true) {
		const auto remaining =
			std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count();
		if (remaining <= 0) {
			throw RemoteControlError(
				std::format("remote control endpoint {}: no complete answer within {} ms", spec_, timeoutMs));
		}
		const std::optional<RemoteControlResponseChunk> chunk = Receive((int)remaining);
		if (!chunk || chunk->requestId != request.requestId) {
			continue;
		}
		if (chunk->index != expected) {
			throw RemoteControlError(std::format("remote control endpoint {}: response chunk {} arrived, expected {}",
												 spec_, chunk->index, expected));
		}
		document += chunk->text.value;
		++expected;
		if (chunk->last != 0) {
			return document;
		}
	}
}
} // namespace pmon::lin::ipc
