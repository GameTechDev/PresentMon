// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "StreamRegistry.h"
#include <catch2/catch_test_macros.hpp>
#include <span>
#include <string>

namespace msr = pmon::lin::msr;

TEST_CASE("StreamRegistry indexes upstream ids for derived outputs", "[unit][ci][measurement]")
{
	msr::StreamRegistry registry;
	const std::string presentStart = "#present_start_ms";
	registry.IndexCatalogUpstreamDependencies("#present_instant_fps", std::span<const std::string>(&presentStart, 1));
	const auto upstream = registry.UpstreamCatalogIds("#present_instant_fps");
	REQUIRE(upstream.size() == 1);
	REQUIRE(upstream[0] == "#present_start_ms");
	REQUIRE(registry.UpstreamCatalogIds("#present_end_ms").empty());
}
