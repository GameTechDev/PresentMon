// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <PresentBench2/render/VulkanRenderer.h>
#include <PresentBench2/wsi/WaylandProtocol.h>

#include <catch2/catch_test_macros.hpp>
#include <stdexcept>

TEST_CASE("presentbench2 composite alpha prefers opaque", "[unit][ci][presentbench2]")
{
	namespace pb2 = pmon::lin::pb2;
	const auto supported = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR | VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
	REQUIRE(pb2::SelectCompositeAlpha(supported) == VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR);
}

TEST_CASE("presentbench2 composite alpha uses deterministic fallback", "[unit][ci][presentbench2]")
{
	namespace pb2 = pmon::lin::pb2;
	const auto supported = VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR | VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
	REQUIRE(pb2::SelectCompositeAlpha(supported) == VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR);
}

TEST_CASE("presentbench2 composite alpha rejects unrecognized modes", "[unit][ci][presentbench2]")
{
	namespace pb2 = pmon::lin::pb2;
	REQUIRE_THROWS_AS(pb2::SelectCompositeAlpha(0), std::runtime_error);
}

TEST_CASE("presentbench2 Wayland version negotiation caps advertised version", "[unit][ci][presentbench2]")
{
	namespace pb2 = pmon::lin::pb2;
	REQUIRE(pb2::SelectWaylandInterfaceVersion(7, 4) == 4u);
	REQUIRE(pb2::SelectWaylandInterfaceVersion(3, 4) == 3u);
}
