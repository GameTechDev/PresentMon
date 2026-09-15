// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <optional>
#include <string>
#include <vector>

struct pollfd;

namespace pmon::lin::vkp {
/// Creates a unique abstract socket address for one capture session.
[[nodiscard]] std::string GenerateAbstractEventSocketSpec();

/// Connects a SEQPACKET client to the abstract socket named by `spec`.
[[nodiscard]] std::optional<int> ConnectAbstractVulkanEventSocket(const std::string& spec);

/// Host-side listener: accepts layer connections and receives fixed-size capture IPC packets.
class VulkanEventListener
{
public:
	VulkanEventListener() = default;
	VulkanEventListener(const VulkanEventListener&) = delete;
	VulkanEventListener& operator=(const VulkanEventListener&) = delete;
	VulkanEventListener(VulkanEventListener&& other) noexcept
		: socketSpec_(std::move(other.socketSpec_))
		, listenFd_(other.listenFd_)
		, clientFds_(std::move(other.clientFds_))
	{
		other.listenFd_ = -1;
	}
	VulkanEventListener& operator=(VulkanEventListener&& other) noexcept
	{
		if (this != &other) {
			Close();
			socketSpec_ = std::move(other.socketSpec_);
			listenFd_ = other.listenFd_;
			clientFds_ = std::move(other.clientFds_);
			other.listenFd_ = -1;
		}
		return *this;
	}
	~VulkanEventListener();

	[[nodiscard]] static std::optional<VulkanEventListener> Create(std::string& errorMessage);

	[[nodiscard]] const std::string& SocketSpec() const { return socketSpec_; }
	[[nodiscard]] int ListenFd() const { return listenFd_; }

	void AcceptNewClients();
	void AppendPollFds(std::vector<pollfd>& pollSet) const;
	[[nodiscard]] const std::vector<int>& ClientFds() const { return clientFds_; }

	void Close();
private:
	std::string socketSpec_;
	int listenFd_ = -1;
	std::vector<int> clientFds_;
};
} // namespace pmon::lin::vkp
