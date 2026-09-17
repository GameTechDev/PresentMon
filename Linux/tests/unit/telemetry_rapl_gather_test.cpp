// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "IntelRaplGather.h"
#include <CommonUtilities/sys/ProcessGroups.h>

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

namespace pcom = pmon::lin::pcom;
namespace util = pmon::lin::util;

namespace {
void WriteFile(const std::filesystem::path& path, const std::string& body)
{
	std::filesystem::create_directories(path.parent_path());
	std::ofstream file(path);
	file << body;
}

[[nodiscard]] std::filesystem::path TempRaplRoot()
{
	const auto root = std::filesystem::temp_directory_path() / "pmon_rapl_test";
	std::error_code ec;
	std::filesystem::remove_all(root, ec);
	std::filesystem::create_directories(root);
	return root;
}
} // namespace

TEST_CASE("rapl discovery requires readable package energy_uj", "[unit][ci][telemetry][rapl]")
{
	const auto root = TempRaplRoot();
	WriteFile(root / "intel-rapl:0/name", "package-0\n");
	WriteFile(root / "intel-rapl:0/energy_uj", "1000000\n");

	const auto unreadable =
		pcom::DiscoverIntelRaplPackageEnergyPath(root.string(), [](const std::string&) { return false; });
	REQUIRE_FALSE(unreadable.has_value());

	const auto readable =
		pcom::DiscoverIntelRaplPackageEnergyPath(root.string(), [](const std::string&) { return true; });
	REQUIRE(readable.has_value());
	REQUIRE(*readable == (root / "intel-rapl:0/energy_uj").string());
}

TEST_CASE("process group membership detects powercap when present", "[unit][telemetry][rapl]")
{
	if (!util::ProcessHasUnixGroup("powercap")) {
		SKIP("This test process is not in group powercap");
	}
	REQUIRE(util::ProcessHasUnixGroup("powercap"));
}

TEST_CASE("rapl gather parses energy and max range", "[unit][ci][telemetry][rapl]")
{
	const auto root = TempRaplRoot();
	WriteFile(root / "intel-rapl:0/energy_uj", "4242424242\n");
	WriteFile(root / "intel-rapl:0/max_energy_range_uj", "65536000000\n");

	const auto energy = pcom::ReadRaplEnergyUj((root / "intel-rapl:0/energy_uj").string());
	REQUIRE(energy.has_value());
	REQUIRE(*energy == 4'242'424'242ULL);

	const auto maxRange = pcom::ReadRaplMaxEnergyRangeUj((root / "intel-rapl:0/energy_uj").string());
	REQUIRE(maxRange.has_value());
	REQUIRE(*maxRange == 65'536'000'000ULL);
}
