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

#include <atomic>
#include <barrier>
#include <chrono>
#include <utility>
#include <vector>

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

TEST_CASE("VulkanEventListener concurrent client connects and sends", "[unit][ci][vulkan_event_listener]")
{
	std::string error;
	auto listenerOpt = vkp::VulkanEventListener::Create(error);
	REQUIRE(listenerOpt.has_value());
	vkp::VulkanEventListener listener = std::move(*listenerOpt);
	const std::string socketSpec = listener.SocketSpec();

	std::atomic<std::size_t> sendOk{0};
	constexpr int kClients = 12;
	std::barrier start{kClients + 1};
	std::vector<std::thread> clients;
	for (int c = 0; c < kClients; ++c) {
		clients.emplace_back([&, c] {
			start.arrive_and_wait();
			const auto clientFd = vkp::ConnectAbstractVulkanEventSocket(socketSpec);
			if (!clientFd.has_value()) {
				return;
			}
			vkp::VulkanCaptureIpcMessage message =
				vkp::MakeCaptureIpcPresentMessage(7000 + c, 1, 100, 200, 1, 0x3000 + c, 0, 0);
			if (send(*clientFd, &message, sizeof(message), MSG_NOSIGNAL) == static_cast<ssize_t>(sizeof(message))) {
				sendOk.fetch_add(1, std::memory_order_relaxed);
			}
			close(*clientFd);
		});
	}

	start.arrive_and_wait();
	for (int attempt = 0; attempt < 300 && listener.ClientFds().size() < static_cast<std::size_t>(kClients);
		 ++attempt) {
		listener.AcceptNewClients();
		std::this_thread::sleep_for(std::chrono::microseconds(500));
	}
	for (std::thread& client : clients) {
		client.join();
	}

	REQUIRE(sendOk.load() == static_cast<std::size_t>(kClients));
	REQUIRE(listener.ClientFds().size() >= static_cast<std::size_t>(kClients));
	listener.Close();
}

TEST_CASE("VulkanEventListener concurrent AcceptNewClients from multiple threads", "[unit][ci][vulkan_event_listener]")
{
	std::string error;
	auto listenerOpt = vkp::VulkanEventListener::Create(error);
	REQUIRE(listenerOpt.has_value());
	vkp::VulkanEventListener listener = std::move(*listenerOpt);
	const std::string socketSpec = listener.SocketSpec();

	std::thread client([&] {
		const auto clientFd = vkp::ConnectAbstractVulkanEventSocket(socketSpec);
		REQUIRE(clientFd.has_value());
		vkp::VulkanCaptureIpcMessage message = vkp::MakeCaptureIpcPresentMessage(1, 1, 1, 2, 1, 0x4000, 0, 0);
		REQUIRE(send(*clientFd, &message, sizeof(message), MSG_NOSIGNAL) == static_cast<ssize_t>(sizeof(message)));
		close(*clientFd);
	});

	std::vector<std::thread> acceptors;
	for (int t = 0; t < 6; ++t) {
		acceptors.emplace_back([&] {
			for (int i = 0; i < 50; ++i) {
				listener.AcceptNewClients();
			}
		});
	}
	client.join();
	for (std::thread& acceptor : acceptors) {
		acceptor.join();
	}
	REQUIRE_NOTHROW(listener.ClientFds());
	listener.Close();
}
