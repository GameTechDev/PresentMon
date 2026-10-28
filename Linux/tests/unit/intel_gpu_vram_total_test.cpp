// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "IntelFdinfoGather.h"
#include "IntelGpuVramTotalQuery.h"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <string>

namespace pcom = pmon::lin::pcom;

namespace {
void WriteFile(const std::filesystem::path& path, const std::string& body)
{
	std::filesystem::create_directories(path.parent_path());
	std::ofstream file(path);
	file << body;
}
} // namespace

TEST_CASE("intel gpu power limit prefers cap over max micro-watts", "[unit][ci][telemetry][intel]")
{
	const std::optional<double> fromCap =
		pcom::IntelGpuPowerLimitWattsFromMicroWatts(uint64_t{2'500'000}, uint64_t{3'000'000});
	REQUIRE(fromCap.has_value());
	REQUIRE(*fromCap == 2.5);

	const std::optional<double> fromMax =
		pcom::IntelGpuPowerLimitWattsFromMicroWatts(std::nullopt, uint64_t{3'000'000});
	REQUIRE(fromMax.has_value());
	REQUIRE(*fromMax == 3.0);

	REQUIRE_FALSE(pcom::IntelGpuPowerLimitWattsFromMicroWatts(std::nullopt, std::nullopt).has_value());
}

TEST_CASE("intel gpu vram total resolve reads sysfs before drm", "[unit][ci][telemetry][intel]")
{
	const auto root = std::filesystem::temp_directory_path() / "pmon_intel_vram_total_test";
	std::error_code ec;
	std::filesystem::remove_all(root, ec);
	const auto sysfsPath = root / "mem_info_vram_total";
	WriteFile(sysfsPath, "8589934592\n");

	const auto resolved = pcom::ResolveIntelGpuVramTotalBytes("0000:03:00.0", "xe", sysfsPath.string());
	REQUIRE(resolved.has_value());
	REQUIRE(*resolved == 8'589'934'592ULL);
}

TEST_CASE("fdinfo rediscover period gate", "[unit][ci][telemetry][fdinfo]")
{
	constexpr uint64_t period = pcom::kIntelFdinfoRediscoverPeriodNs;
	REQUIRE_FALSE(pcom::ShouldRediscoverIntelFdinfoPaths(period, 0, period));
	REQUIRE_FALSE(pcom::ShouldRediscoverIntelFdinfoPaths(period + period / 2, period, period));
	REQUIRE(pcom::ShouldRediscoverIntelFdinfoPaths(period + period, period, period));
}
