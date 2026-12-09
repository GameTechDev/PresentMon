// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "CaptureTestUtil.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_message.hpp>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

#include <unistd.h>

#ifndef PMON_PRESENTMON_EXE
#define PMON_PRESENTMON_EXE "presentmon"
#endif

#ifndef PMON_SOURCE_DIR
#define PMON_SOURCE_DIR "."
#endif

namespace {
using pmon::lin::test::AnalyzeFrameCsvGpuColumns;
using pmon::lin::test::EveryFrameCsvColumnHasSample;
using pmon::lin::test::HasGraphicalSession;
using pmon::lin::test::HeaderHasCompatiblePresentColumns;
using pmon::lin::test::ParseDoubleField;
using pmon::lin::test::ParseUint64Field;
using pmon::lin::test::RunCaptureCommand;

[[nodiscard]] std::filesystem::path GravityMarkRootFromEnv()
{
	if (const char* envRoot = std::getenv("GRAVITYMARK_DIR"); envRoot != nullptr && envRoot[0] != '\0') {
		return std::filesystem::path(envRoot);
	}
	if (const char* targets = std::getenv("PMON_VALIDATION_TARGETS_DIR"); targets != nullptr && targets[0] != '\0') {
		return std::filesystem::path(targets) / "GravityMark";
	}
	const char* home = std::getenv("HOME");
	if (home != nullptr && home[0] != '\0') {
		const std::filesystem::path desktop =
			std::filesystem::path(home) / "Desktop" / "Validation Targets" / "GravityMark";
		if (std::filesystem::exists(desktop / "bin" / "GravityMark.x64")) {
			return desktop;
		}
	}
	return std::filesystem::path(PMON_SOURCE_DIR) / "GravityMark";
}

[[nodiscard]] std::optional<std::filesystem::path> GravityMarkBinary()
{
	const std::filesystem::path bin = GravityMarkRootFromEnv() / "bin" / "GravityMark.x64";
	if (!std::filesystem::exists(bin)) {
		return std::nullopt;
	}
	return bin;
}

constexpr const char* kBasicCaptureDurationSeconds = "15";
constexpr const char* kTelemetryCaptureDurationSeconds = "22";
constexpr std::uint64_t kMinSummaryFrames = 25;
constexpr std::size_t kMinFrameCsvRows = 25;
constexpr std::size_t kMinFrameCsvGpuMetricRows = 12;
} // namespace

TEST_CASE("gravitymark present capture end-to-end", "[integration][gravitymark]")
{
	REQUIRE(HasGraphicalSession());
	const auto gm = GravityMarkBinary();
	if (!gm.has_value()) {
		SKIP("GravityMark not installed (optional validation target)");
	}

	const std::filesystem::path vklayerDir = std::filesystem::path(PMON_PRESENTMON_EXE).parent_path() / "vklayer";
	REQUIRE(std::filesystem::exists(vklayerDir / "libpmon_vulkan_layer.so"));
	const std::filesystem::path benchmarkScript =
		std::filesystem::path(PMON_SOURCE_DIR) / "scripts" / "run-gravitymark-vk-benchmark.sh";
	REQUIRE(std::filesystem::exists(benchmarkScript));

	const std::vector<std::string> cmd{
		PMON_PRESENTMON_EXE, "--duration", kBasicCaptureDurationSeconds, "--", benchmarkScript.string(),
	};

	const auto run = RunCaptureCommand(cmd);
	INFO(run.combinedOutput);
	REQUIRE(run.exitCode == 0);

	const auto frames = ParseUint64Field(run.combinedOutput, "frames:");
	REQUIRE(frames.has_value());
	REQUIRE(*frames > kMinSummaryFrames);

	const auto fps = ParseDoubleField(run.combinedOutput, "fps_avg:");
	REQUIRE(fps.has_value());
	REQUIRE(*fps > 0.0);

	const auto expectedFrames = std::filesystem::current_path() / "run-gravitymark-vk-benchmark_frames.csv";
	std::error_code ec;
	const auto resolvedFrames = std::filesystem::weakly_canonical(expectedFrames, ec);
	REQUIRE_FALSE(ec);
	REQUIRE(std::filesystem::exists(resolvedFrames));
	REQUIRE(EveryFrameCsvColumnHasSample(resolvedFrames));
}

TEST_CASE("gravitymark telemetry in frame csv reports intel gpu load and core clock",
		  "[integration][gravitymark][telemetry]")
{
	REQUIRE(HasGraphicalSession());
	const auto gm = GravityMarkBinary();
	if (!gm.has_value()) {
		SKIP("GravityMark not installed (optional validation target)");
	}

	const std::filesystem::path vklayerDir = std::filesystem::path(PMON_PRESENTMON_EXE).parent_path() / "vklayer";
	REQUIRE(std::filesystem::exists(vklayerDir / "libpmon_vulkan_layer.so"));
	REQUIRE(std::filesystem::exists(vklayerDir / "VkLayer_PresentMon.json"));
	const std::filesystem::path benchmarkScript =
		std::filesystem::path(PMON_SOURCE_DIR) / "scripts" / "run-gravitymark-vk-benchmark.sh";
	REQUIRE(std::filesystem::exists(benchmarkScript));

	const std::vector<std::string> cmd{PMON_PRESENTMON_EXE, "--duration", kTelemetryCaptureDurationSeconds,
									   "--all-columns",		"--",		  benchmarkScript.string()};

	const auto expectedFrames = std::filesystem::current_path() / "run-gravitymark-vk-benchmark_frames.csv";

	const auto run = RunCaptureCommand(cmd);
	INFO(run.combinedOutput);
	REQUIRE(run.exitCode == 0);

	const auto gpuUtilMean = ParseDoubleField(run.combinedOutput, "gpu_util_pct_avg:");
	REQUIRE(gpuUtilMean.has_value());
	REQUIRE(*gpuUtilMean > 20.0);

	std::error_code ec;
	const auto resolvedFrames = std::filesystem::weakly_canonical(expectedFrames, ec);
	REQUIRE_FALSE(ec);
	REQUIRE(std::filesystem::exists(resolvedFrames));

	REQUIRE(HeaderHasCompatiblePresentColumns(resolvedFrames));

	const auto stats = AnalyzeFrameCsvGpuColumns(resolvedFrames);
	INFO("frame rows=" << stats.dataRows << " application_rows=" << stats.applicationRows << " gpu_load_rows="
					   << stats.gpuLoadRows << " gpu_memory_total_rows=" << stats.gpuMemoryTotalRows
					   << " gpu_core_clock_rows=" << stats.gpuCoreClockRows);
	REQUIRE(stats.foundApplicationColumn);
	REQUIRE(stats.foundGpuUtilizationColumn);
	REQUIRE(stats.foundGpuMemoryTotalColumn);
	REQUIRE(stats.foundGpuFrequencyColumn);
	REQUIRE(stats.dataRows > kMinFrameCsvRows);
	REQUIRE(stats.applicationRows == stats.dataRows);
	REQUIRE(stats.gpuLoadRows > kMinFrameCsvGpuMetricRows);
	REQUIRE(stats.maxGpuLoad > 20.0);
	REQUIRE(stats.gpuMemoryTotalRows == stats.dataRows);
	REQUIRE(stats.maxGpuMemoryTotalBytes > 1024ULL * 1024 * 1024);
	REQUIRE(stats.gpuCoreClockRows > kMinFrameCsvGpuMetricRows);
	REQUIRE(stats.maxGpuCoreClockMhz > 500.0);

	const auto cpuPowerMean = ParseDoubleField(run.combinedOutput, "cpu_power_w_avg:");
	if (cpuPowerMean.has_value()) {
		REQUIRE(*cpuPowerMean > 5.0);
	} else if (access("/sys/class/powercap/intel-rapl/intel-rapl:0/energy_uj", R_OK) == 0) {
		FAIL("RAPL energy_uj is readable but capture reported no cpu_power_w_avg");
	}
}
