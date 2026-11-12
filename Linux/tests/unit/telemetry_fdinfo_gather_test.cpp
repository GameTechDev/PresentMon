// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "IntelFdinfoGather.h"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

namespace pcom = pmon::lin::pcom;

namespace {
void WriteFdinfoFile(const std::filesystem::path& path, const std::string& body)
{
	std::filesystem::create_directories(path.parent_path());
	std::ofstream file(path);
	file << body;
}

[[nodiscard]] std::filesystem::path TempProcRoot()
{
	const auto root = std::filesystem::temp_directory_path() / "pmon_fdinfo_test";
	std::error_code ec;
	std::filesystem::remove_all(root, ec);
	std::filesystem::create_directories(root);
	return root;
}
} // namespace

TEST_CASE("fdinfo discovery dedupes drm-client-id", "[unit][ci][telemetry][fdinfo]")
{
	const auto procRoot = TempProcRoot();
	const int fakePid = 4242;
	const auto fdinfoDir = procRoot / std::to_string(fakePid) / "fdinfo";

	const std::string header = "drm-driver: i915\n"
							   "drm-pdev: 0000:67:00.0\n"
							   "drm-client-id: 99\n";

	WriteFdinfoFile(fdinfoDir / "10", header + "drm-engine-render: 1000\n");
	WriteFdinfoFile(fdinfoDir / "11", header + "drm-engine-render: 9000\n");

	const auto paths = pcom::DiscoverIntelFdinfoPathsForDriver(fakePid, procRoot.string(), "i915");
	REQUIRE(paths.size() == 1);
}

TEST_CASE("fdinfo gather sums engine time across unique clients", "[unit][ci][telemetry][fdinfo]")
{
	const auto procRoot = TempProcRoot();
	const int fakePid = 5150;
	const auto fdinfoDir = procRoot / std::to_string(fakePid) / "fdinfo";

	WriteFdinfoFile(fdinfoDir / "1", "drm-driver: i915\n"
									 "drm-pdev: 0000:67:00.0\n"
									 "drm-client-id: 1\n"
									 "drm-engine-render: 1000000\n");
	WriteFdinfoFile(fdinfoDir / "2", "drm-driver: i915\n"
									 "drm-pdev: 0000:67:00.0\n"
									 "drm-client-id: 2\n"
									 "drm-engine-render: 2500000\n");

	const auto paths = pcom::DiscoverIntelFdinfoPathsForDriver(fakePid, procRoot.string(), "i915");
	REQUIRE(paths.size() == 2);

	const auto gpus = pcom::GatherIntelFdinfoFromPaths(paths);
	REQUIRE(gpus.size() == 1);
	const auto& gpu = gpus.at("0000:67:00.0");
	REQUIRE(gpu.engineNs == 3'500'000);
}

TEST_CASE("fdinfo gather ignores non-intel drivers", "[unit][ci][telemetry][fdinfo]")
{
	const auto procRoot = TempProcRoot();
	const int fakePid = 6161;
	const auto fdinfoDir = procRoot / std::to_string(fakePid) / "fdinfo";

	WriteFdinfoFile(fdinfoDir / "1", "drm-driver: amdgpu\n"
									 "drm-pdev: 0000:03:00.0\n"
									 "drm-client-id: 1\n"
									 "drm-engine-render: 999\n");

	const auto paths = pcom::DiscoverIntelFdinfoPathsForDriver(fakePid, procRoot.string(), "i915");
	REQUIRE(paths.empty());
}

TEST_CASE("fdinfo gather re-read reflects updated engine counter", "[unit][ci][telemetry][fdinfo]")
{
	const auto procRoot = TempProcRoot();
	const int fakePid = 7171;
	const auto file = procRoot / std::to_string(fakePid) / "fdinfo" / "3";

	WriteFdinfoFile(file, "drm-driver: i915\n"
						  "drm-pdev: 0000:67:00.0\n"
						  "drm-client-id: 7\n"
						  "drm-engine-render: 100\n");

	const std::vector<std::string> paths = {file.string()};
	auto gpus = pcom::GatherIntelFdinfoFromPaths(paths);
	REQUIRE(gpus.at("0000:67:00.0").engineNs == 100);

	WriteFdinfoFile(file, "drm-driver: i915\n"
						  "drm-pdev: 0000:67:00.0\n"
						  "drm-client-id: 7\n"
						  "drm-engine-render: 250\n");

	gpus = pcom::GatherIntelFdinfoFromPaths(paths);
	REQUIRE(gpus.at("0000:67:00.0").engineNs == 250);
}

TEST_CASE("fdinfo discovery filters by drm-driver", "[unit][ci][telemetry][fdinfo]")
{
	const auto procRoot = TempProcRoot();
	const int fakePid = 8181;
	const auto fdinfoDir = procRoot / std::to_string(fakePid) / "fdinfo";

	WriteFdinfoFile(fdinfoDir / "1", "drm-driver: i915\n"
									 "drm-pdev: 0000:67:00.0\n"
									 "drm-client-id: 1\n");
	WriteFdinfoFile(fdinfoDir / "2", "drm-driver: xe\n"
									 "drm-pdev: 0000:03:00.0\n"
									 "drm-client-id: 2\n"
									 "drm-cycles-rcs: 10\n"
									 "drm-total-cycles-rcs: 100\n");

	const auto i915Paths = pcom::DiscoverIntelFdinfoPathsForDriver(fakePid, procRoot.string(), "i915");
	REQUIRE(i915Paths.size() == 1);
	const auto xePaths = pcom::DiscoverIntelFdinfoPathsForDriver(fakePid, procRoot.string(), "xe");
	REQUIRE(xePaths.size() == 1);
}

TEST_CASE("fdinfo rediscover period gate", "[unit][ci][telemetry][fdinfo]")
{
	constexpr uint64_t period = pcom::kIntelFdinfoRediscoverPeriodNs;
	REQUIRE_FALSE(pcom::ShouldRediscoverIntelFdinfoPaths(period, 0, period));
	REQUIRE_FALSE(pcom::ShouldRediscoverIntelFdinfoPaths(period + period / 2, period, period));
	REQUIRE(pcom::ShouldRediscoverIntelFdinfoPaths(period + period, period, period));
}

TEST_CASE("fdinfo gather parses xe RCS cycle lines", "[unit][ci][telemetry][fdinfo]")
{
	const auto procRoot = TempProcRoot();
	const int fakePid = 9191;
	const auto file = procRoot / std::to_string(fakePid) / "fdinfo" / "4";

	WriteFdinfoFile(file, "drm-driver: xe\n"
						  "drm-pdev: 0000:03:00.0\n"
						  "drm-client-id: 4\n"
						  "drm-cycles-rcs: 40\n"
						  "drm-total-cycles-rcs: 200\n");

	const auto rows = pcom::GatherIntelFdinfoClientRcsFromPaths({file.string()});
	REQUIRE(rows.size() == 1);
	REQUIRE(rows.front().cycles == 40);
	REQUIRE(rows.front().totalCycles == 200);
}

TEST_CASE("xe RCS util load matches delta ratio sum", "[unit][ci][telemetry][fdinfo]")
{
	std::map<std::string, pcom::IntelFdinfoClientRcs> prev;
	const pcom::IntelFdinfoClientRcs sample1{
		.clientId = "1", .pciBdf = "0000:03:00.0", .cycles = 100, .totalCycles = 1000};
	(void)pcom::ComputeXeRcsUtilLoadPercent({sample1}, prev);
	const pcom::IntelFdinfoClientRcs sample2{
		.clientId = "1", .pciBdf = "0000:03:00.0", .cycles = 200, .totalCycles = 2000};
	const double load = pcom::ComputeXeRcsUtilLoadPercent({sample2}, prev);
	REQUIRE(load == 10.0);
}

TEST_CASE("fdinfo gather uses drm-total-local0 when resident fields absent", "[unit][ci][telemetry][fdinfo]")
{
	std::map<std::string, pcom::IntelFdinfoGpuState> byBdf;
	const std::string text = "drm-driver: i915\n"
							 "drm-pdev: 0000:00:02.0\n"
							 "drm-client-id: 3\n"
							 "drm-total-local0: 4194304\n";
	pcom::MergeIntelFdinfoText(text, byBdf);
	REQUIRE(byBdf.size() == 1);
	REQUIRE(byBdf.at("0000:00:02.0").vramBytes == 4'194'304);
}

TEST_CASE("fdinfo gather prefers resident vram over drm-total-local0", "[unit][ci][telemetry][fdinfo]")
{
	std::map<std::string, pcom::IntelFdinfoGpuState> byBdf;
	const std::string text = "drm-driver: i915\n"
							 "drm-pdev: 0000:00:02.0\n"
							 "drm-client-id: 4\n"
							 "drm-resident-local0: 1048576\n"
							 "drm-total-local0: 4194304\n";
	pcom::MergeIntelFdinfoText(text, byBdf);
	REQUIRE(byBdf.at("0000:00:02.0").vramBytes == 1'048'576);
}

TEST_CASE("fdinfo gather prefers resident vram when total lines appear first", "[unit][ci][telemetry][fdinfo]")
{
	std::map<std::string, pcom::IntelFdinfoGpuState> byBdf;
	const std::string text = "drm-driver: i915\n"
							 "drm-pdev: 0000:00:02.0\n"
							 "drm-client-id: 5\n"
							 "drm-total-local0: 4194304\n"
							 "drm-resident-local0: 1048576\n";
	pcom::MergeIntelFdinfoText(text, byBdf);
	REQUIRE(byBdf.at("0000:00:02.0").vramBytes == 1'048'576);
}

TEST_CASE("fdinfo gather reads engine counter from i915 fdinfo", "[unit][ci][telemetry][fdinfo]")
{
	const auto procRoot = TempProcRoot();
	const int fakePid = 10101;
	const auto fdinfoDir = procRoot / std::to_string(fakePid) / "fdinfo";
	WriteFdinfoFile(fdinfoDir / "1", "drm-driver: i915\n"
									 "drm-pdev: 0000:67:00.0\n"
									 "drm-client-id: 1\n"
									 "drm-engine-render: 1\n");
	const auto paths = pcom::DiscoverIntelFdinfoPathsForDriver(fakePid, procRoot.string(), "i915");
	const auto gpus = pcom::GatherIntelFdinfoFromPaths(paths);
	REQUIRE(gpus.at("0000:67:00.0").engineNs == 1);
}
