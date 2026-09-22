// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <VulkanLayerHost/VulkanCaptureHost.h>
#include <VulkanLayerHost/VulkanCaptureIpc.h>

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <barrier>
#include <cstdint>
#include <thread>
#include <vector>

namespace vkp = pmon::lin::vkp;

TEST_CASE("Vulkan capture host present-based lock uses first qualifying present", "[unit][ci][vulkan][present-lock]")
{
	vkp::VulkanCaptureHost host;
	host.SetPresentBasedWorkloadLock(true);
	std::atomic<int> notifiedPid{-1};
	host.SetLockedPidHandler([&](const int pid) { notifiedPid.store(pid); });

	vkp::VulkanCaptureIpcMessage activation = vkp::MakeCaptureIpcTargetActivationMessage(4242, 1'000'000);
	host.InjectIpcMessageForUnitTest(activation);
	REQUIRE_FALSE(host.LockedPresenterPid().has_value());
	REQUIRE(notifiedPid.load() == -1);

	vkp::VulkanCaptureIpcMessage present = vkp::MakeCaptureIpcPresentMessage(7777, 1, 100, 200, 1, 0x1000, 0, 0);
	host.InjectIpcMessageForUnitTest(present);
	REQUIRE(host.LockedPresenterPid().has_value());
	REQUIRE(*host.LockedPresenterPid() == 7777);
	REQUIRE(notifiedPid.load() == 7777);

	vkp::VulkanCaptureIpcMessage otherPidPresent =
		vkp::MakeCaptureIpcPresentMessage(8888, 1, 300, 400, 1, 0x2000, 0, 0);
	host.InjectIpcMessageForUnitTest(otherPidPresent);
	REQUIRE(*host.LockedPresenterPid() == 7777);
}

TEST_CASE("Vulkan capture host clear workload lock resets presenter", "[unit][ci][vulkan][present-lock]")
{
	vkp::VulkanCaptureHost host;
	host.SetPresentBasedWorkloadLock(true);
	vkp::VulkanCaptureIpcMessage present = vkp::MakeCaptureIpcPresentMessage(1234, 1, 100, 200, 1, 0x1000, 0, 0);
	host.InjectIpcMessageForUnitTest(present);
	REQUIRE(host.LockedPresenterPid().has_value());
	host.ClearWorkloadLock();
	REQUIRE_FALSE(host.LockedPresenterPid().has_value());
}

TEST_CASE("VulkanCaptureHost concurrent IPC inject honors single present-based lock notification",
		  "[unit][ci][vulkan_capture_host]")
{
	vkp::VulkanCaptureHost host;
	host.SetPresentBasedWorkloadLock(true);
	std::atomic<int> lockNotifications{0};
	host.SetLockedPidHandler([&](const int) { lockNotifications.fetch_add(1, std::memory_order_relaxed); });

	constexpr int kThreads = 8;
	constexpr int kMessagesPerThread = 100;
	std::barrier start{kThreads + 1};
	std::vector<std::thread> threads;
	for (int t = 0; t < kThreads; ++t) {
		threads.emplace_back([&, t] {
			start.arrive_and_wait();
			for (int i = 0; i < kMessagesPerThread; ++i) {
				const int pid = 5000 + t;
				vkp::VulkanCaptureIpcMessage present = vkp::MakeCaptureIpcPresentMessage(
					pid, 1, static_cast<std::uint64_t>(i), static_cast<std::uint64_t>(i + 1), 1, 0x1000 + t, 0, 0);
				host.InjectIpcMessageForUnitTest(present);
			}
		});
	}
	start.arrive_and_wait();
	for (std::thread& thread : threads) {
		thread.join();
	}

	const std::optional<int> locked = host.LockedPresenterPid();
	REQUIRE(locked.has_value());
	REQUIRE(lockNotifications.load() == 1);
}

TEST_CASE("VulkanCaptureHost concurrent inject and clear workload lock", "[unit][ci][vulkan_capture_host]")
{
	vkp::VulkanCaptureHost host;
	host.SetPresentBasedWorkloadLock(true);

	std::atomic<bool> stop{false};
	std::thread clearer([&] {
		while (!stop.load(std::memory_order_relaxed)) {
			host.ClearWorkloadLock();
		}
	});

	std::vector<std::thread> injectors;
	for (int t = 0; t < 6; ++t) {
		injectors.emplace_back([&, t] {
			for (int i = 0; i < 80; ++i) {
				vkp::VulkanCaptureIpcMessage present =
					vkp::MakeCaptureIpcPresentMessage(6000 + t, 1, 10, 20, 1, 0x2000, 0, 0);
				host.InjectIpcMessageForUnitTest(present);
			}
		});
	}
	for (std::thread& thread : injectors) {
		thread.join();
	}
	stop.store(true);
	clearer.join();
	REQUIRE_NOTHROW(host.LockedPresenterPid());
}
