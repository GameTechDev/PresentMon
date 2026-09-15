// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <VulkanLayerHost/VulkanEventTransport.h>

#include <VulkanLayerHost/VulkanCaptureIpc.h>

#include <cstddef>
#include <optional>
#include <spdlog/spdlog.h>

#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <string>
#include <sys/poll.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <array>
#include <format>
#include <utility>
#include <vector>

namespace pmon::lin::vkp {
namespace {
using namespace std::string_literals;

[[nodiscard]] bool SetNonBlocking(int fd)
{
	const int flags = fcntl(fd, F_GETFL, 0);
	if (flags < 0) {
		return false;
	}
	return fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

[[nodiscard]] bool FillAbstractSockAddr(const std::string& spec, sockaddr_un& addr, socklen_t& outLen)
{
	if (!spec.starts_with('@')) {
		return false;
	}
	const std::string name = spec.substr(1);
	if (name.empty() || name.size() > sizeof(addr.sun_path) - 2) {
		return false;
	}
	addr = {};
	addr.sun_family = AF_UNIX;
	addr.sun_path[0] = '\0';
	std::memcpy(addr.sun_path + 1, name.data(), name.size());
	outLen = static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + 1 + name.size());
	return true;
}

[[nodiscard]] std::optional<int> CreateSeqpacketSocket()
{
	const int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
	if (fd < 0) {
		return std::nullopt;
	}
	return fd;
}
} // namespace

std::string GenerateAbstractEventSocketSpec()
{
	std::array<unsigned char, 3> bytes{};
	if (getrandom(bytes.data(), bytes.size(), GRND_NONBLOCK) < 0) {
		for (auto& b : bytes) {
			b = static_cast<unsigned char>(random() & 0xFF);
		}
	}
	const std::string salt = std::format("{:02x}{:02x}{:02x}", bytes[0], bytes[1], bytes[2]);
	return std::format("@{}{}/{}", kPmonAbstractSocketPrefix, getpid(), salt);
}

std::optional<int> ConnectAbstractVulkanEventSocket(const std::string& spec)
{
	sockaddr_un addr{};
	socklen_t addrLen = 0;
	if (!FillAbstractSockAddr(spec, addr, addrLen)) {
		return std::nullopt;
	}

	const auto fdOpt = CreateSeqpacketSocket();
	if (!fdOpt) {
		return std::nullopt;
	}
	const int fd = *fdOpt;

	if (connect(fd, reinterpret_cast<sockaddr*>(&addr), addrLen) != 0) {
		close(fd);
		return std::nullopt;
	}
	spdlog::debug("connected Vulkan capture event socket client fd={} spec='{}'", fd, spec);
	return fd;
}

VulkanEventListener::~VulkanEventListener() { Close(); }

std::optional<VulkanEventListener> VulkanEventListener::Create(std::string& errorMessage)
{
	VulkanEventListener listener;
	listener.socketSpec_ = GenerateAbstractEventSocketSpec();

	sockaddr_un addr{};
	socklen_t addrLen = 0;
	if (!FillAbstractSockAddr(listener.socketSpec_, addr, addrLen)) {
		errorMessage = "internal error: invalid generated abstract socket spec";
		return std::nullopt;
	}

	const auto fdOpt = CreateSeqpacketSocket();
	if (!fdOpt) {
		errorMessage = std::string{"socket(AF_UNIX) failed: "} + std::strerror(errno);
		return std::nullopt;
	}
	listener.listenFd_ = *fdOpt;

	if (bind(listener.listenFd_, reinterpret_cast<sockaddr*>(&addr), addrLen) != 0) {
		errorMessage = std::string{"bind(abstract) failed: "} + std::strerror(errno);
		close(listener.listenFd_);
		listener.listenFd_ = -1;
		return std::nullopt;
	}
	if (listen(listener.listenFd_, 8) != 0) {
		errorMessage = std::string{"listen failed: "} + std::strerror(errno);
		close(listener.listenFd_);
		listener.listenFd_ = -1;
		return std::nullopt;
	}
	if (!SetNonBlocking(listener.listenFd_)) {
		errorMessage = "fcntl O_NONBLOCK failed on Vulkan capture event listen socket";
		close(listener.listenFd_);
		listener.listenFd_ = -1;
		return std::nullopt;
	}

	spdlog::info("Vulkan capture event listener on abstract socket spec='{}'", listener.socketSpec_);
	return std::optional<VulkanEventListener>{std::move(listener)};
}

void VulkanEventListener::AcceptNewClients()
{
	if (listenFd_ < 0) {
		return;
	}
	while (true) {
		const int client = accept(listenFd_, nullptr, nullptr);
		if (client < 0) {
			if (errno == EAGAIN || errno == EWOULDBLOCK) {
				break;
			}
			spdlog::warn("accept on Vulkan capture event socket failed: {}", std::strerror(errno));
			break;
		}
		if (!SetNonBlocking(client)) {
			spdlog::warn("fcntl O_NONBLOCK failed on Vulkan capture event client fd={}", client);
			close(client);
			continue;
		}
		clientFds_.push_back(client);
		pid_t peerPid = -1;
		struct ucred cred{};
		socklen_t credLen = sizeof(cred);
		if (getsockopt(client, SOL_SOCKET, SO_PEERCRED, &cred, &credLen) == 0) {
			peerPid = cred.pid;
		}
		spdlog::debug("Vulkan capture event client connected fd={} pid={}", client, peerPid);
	}
}

void VulkanEventListener::AppendPollFds(std::vector<pollfd>& pollSet) const
{
	if (listenFd_ >= 0) {
		pollSet.push_back(pollfd{.fd = listenFd_, .events = POLLIN, .revents = 0});
	}
	for (const int fd : clientFds_) {
		pollSet.push_back(pollfd{.fd = fd, .events = POLLIN, .revents = 0});
	}
}

void VulkanEventListener::Close()
{
	for (const int fd : clientFds_) {
		close(fd);
	}
	clientFds_.clear();
	if (listenFd_ >= 0) {
		close(listenFd_);
		listenFd_ = -1;
	}
}
} // namespace pmon::lin::vkp
