// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <VulkanLayerHost/VulkanCaptureHost.h>
#include <VulkanLayerHost/VulkanCaptureIpc.h>

#include <catch2/catch_test_macros.hpp>

#include <atomic>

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
