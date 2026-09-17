// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "IntelXeGtClockDiscover.h"

#include <atomic>
#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

namespace {
std::atomic<int> gTempDrmRootCounter{0};
}

namespace pcom = pmon::lin::pcom;

namespace {
void TouchFile(const std::filesystem::path& path)
{
	std::filesystem::create_directories(path.parent_path());
	std::ofstream file(path);
	file << "1";
}

void TouchDir(const std::filesystem::path& path) { std::filesystem::create_directories(path); }

[[nodiscard]] std::filesystem::path TempDrmRoot()
{
	const auto root = std::filesystem::temp_directory_path() /
					  ("pmon_xe_gt_test_" + std::to_string(gTempDrmRootCounter.fetch_add(1)));
	std::error_code ec;
	std::filesystem::remove_all(root, ec);
	return root;
}
} // namespace

TEST_CASE("xe gt discover finds act_freq under tile0 gt with rcs engine", "[unit][ci][telemetry][xe_gt]")
{
	const auto drmRoot = TempDrmRoot();
	const auto tile0 = drmRoot / "renderD128" / "device" / "tile0";
	const auto gtRoot = tile0 / "gt0";
	TouchDir(gtRoot / "engines" / "rcs");
	const auto actFreq = gtRoot / "freq0" / "act_freq";
	TouchFile(actFreq);
	{
		std::ofstream file(actFreq, std::ios::trunc);
		file << "2400";
	}
	REQUIRE(std::filesystem::exists(tile0));
	REQUIRE(std::filesystem::exists(gtRoot / "engines" / "rcs"));
	REQUIRE(std::filesystem::exists(actFreq));

	std::optional<std::string> manualPath;
	for (const std::filesystem::directory_entry& gtEntry : std::filesystem::directory_iterator(tile0)) {
		const std::string gtName = gtEntry.path().filename().string();
		if (!gtName.starts_with("gt")) {
			continue;
		}
		const std::filesystem::path rcsPath = gtEntry.path() / "engines" / "rcs";
		const std::filesystem::path actFreqPath = gtEntry.path() / "freq0" / "act_freq";
		if (std::filesystem::exists(rcsPath) && std::filesystem::exists(actFreqPath)) {
			manualPath = actFreqPath.string();
			break;
		}
	}
	REQUIRE(manualPath.has_value());

	const auto path = pcom::DiscoverXeGtActFreqPathForRender("renderD128", drmRoot.string());
	REQUIRE(path.has_value());
	REQUIRE(*path == *manualPath);
}

TEST_CASE("xe gt discover skips gt without rcs engine", "[unit][ci][telemetry][xe_gt]")
{
	const auto drmRoot = TempDrmRoot();
	const auto gtRoot = drmRoot / "renderD128" / "device" / "tile0" / "gt1";
	const auto actFreq = gtRoot / "freq0" / "act_freq";
	TouchFile(actFreq);
	{
		std::ofstream file(actFreq, std::ios::trunc);
		file << "1200";
	}

	const auto path = pcom::DiscoverXeGtActFreqPathForRender("renderD128", drmRoot.string());
	REQUIRE_FALSE(path.has_value());
}
