// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <CommonUtilities/MonotonicClock.h>
#include <VulkanLayerHost/VulkanCaptureIpc.h>

#include <catch2/catch_test_macros.hpp>

namespace util = pmon::lin::util;
namespace vkp = pmon::lin::vkp;

TEST_CASE("monotonic clock advances", "[unit][ci]")
{
	const auto t0 = util::MonotonicNowNs();
	const auto t1 = util::MonotonicNowNs();
	REQUIRE(t1 >= t0);
}

TEST_CASE("Vulkan capture ipc version is stable", "[unit][ci]")
{
	REQUIRE(vkp::kVulkanCaptureIpcVersion == 5);
	REQUIRE(sizeof(vkp::VulkanCaptureIpcMessage) == 56);
}
