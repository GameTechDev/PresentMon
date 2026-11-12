// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "IntelGpuHwmonCommon.h"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <optional>

namespace intel_hwmon = pmon::lin::msr::intel_hwmon;

TEST_CASE("intel gpu power limit prefers cap over max micro-watts", "[unit][ci][telemetry][intel]")
{
	const std::optional<double> fromCap =
		intel_hwmon::SelectIntelGpuPowerLimitWatts(uint64_t{2'500'000}, uint64_t{3'000'000});
	REQUIRE(fromCap.has_value());
	REQUIRE(*fromCap == 2.5);

	const std::optional<double> fromMax = intel_hwmon::SelectIntelGpuPowerLimitWatts(std::nullopt, uint64_t{3'000'000});
	REQUIRE(fromMax.has_value());
	REQUIRE(*fromMax == 3.0);

	REQUIRE_FALSE(intel_hwmon::SelectIntelGpuPowerLimitWatts(std::nullopt, std::nullopt).has_value());
}
