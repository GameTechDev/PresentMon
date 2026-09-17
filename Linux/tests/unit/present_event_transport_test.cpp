// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <VulkanLayerHost/VulkanCaptureIpc.h>
#include <VulkanLayerHost/VulkanEventTransport.h>

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <string>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#include <thread>

#include <chrono>
#include <utility>

namespace vkp = pmon::lin::vkp;

TEST_CASE("abstract event socket spec format", "[unit][ci]")
{
	const std::string spec = vkp::GenerateAbstractEventSocketSpec();
	REQUIRE(spec.starts_with('@'));
	const std::string name = spec.substr(1);
	REQUIRE(name.starts_with(vkp::kPmonAbstractSocketPrefix));
	const std::string afterPrefix = name.substr(std::string_view{vkp::kPmonAbstractSocketPrefix}.size());
	const std::size_t saltSlash = afterPrefix.rfind('/');
	REQUIRE(saltSlash != std::string::npos);
	REQUIRE(afterPrefix.substr(saltSlash + 1).size() == 6);
	REQUIRE(afterPrefix.substr(0, saltSlash) == std::to_string(getpid()));
}

TEST_CASE("abstract Vulkan capture event round trip", "[unit][ci]")
{
	std::string error;
	auto listenerOpt = vkp::VulkanEventListener::Create(error);
	REQUIRE(listenerOpt.has_value());
	vkp::VulkanEventListener listener = std::move(*listenerOpt);
	const std::string socketSpec = listener.SocketSpec();

	std::thread client([&] {
		const auto clientFd = vkp::ConnectAbstractVulkanEventSocket(socketSpec);
		REQUIRE(clientFd.has_value());
		vkp::VulkanCaptureIpcMessage message{};
		message.version = vkp::kVulkanCaptureIpcVersion;
		message.presentStartNs = 100;
		message.presentEndNs = 200;
		REQUIRE(send(*clientFd, &message, sizeof(message), MSG_NOSIGNAL) == static_cast<ssize_t>(sizeof(message)));
		close(*clientFd);
	});

	for (int attempt = 0; attempt < 200 && listener.ClientFds().empty(); ++attempt) {
		listener.AcceptNewClients();
		if (listener.ClientFds().empty()) {
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
	}
	client.join();
	REQUIRE_FALSE(listener.ClientFds().empty());

	vkp::VulkanCaptureIpcMessage received{};
	const ssize_t n = recv(listener.ClientFds().front(), &received, sizeof(received), 0);
	REQUIRE(n == static_cast<ssize_t>(sizeof(received)));
	REQUIRE(received.version == vkp::kVulkanCaptureIpcVersion);
	REQUIRE(received.messageType == static_cast<uint32_t>(vkp::CaptureIpcMessageType::Present));
	REQUIRE(received.presentStartNs == 100);
	REQUIRE(received.presentEndNs == 200);

	listener.Close();
}
