// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <algorithm>
#include <array>
#include <catch2/catch_test_macros.hpp>

#include "catch2/catch_message.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <stdio.h>
#include <unistd.h>
#include <stdlib.h>
#include <string>
#include <system_error>
#include <vector>

#ifndef PMON_PRESENTMON_EXE
#define PMON_PRESENTMON_EXE "presentmon"
#endif

#ifndef PMON_SOURCE_DIR
#define PMON_SOURCE_DIR "."
#endif

namespace {
[[nodiscard]] bool HasGraphicalSession()
{
	const char* display = std::getenv("DISPLAY");
	const char* wayland = std::getenv("WAYLAND_DISPLAY");
	return (display != nullptr && display[0] != '\0') || (wayland != nullptr && wayland[0] != '\0');
}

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
	const std::filesystem::path root = GravityMarkRootFromEnv();

	const std::filesystem::path bin = root / "bin" / "GravityMark.x64";
	if (!std::filesystem::exists(bin)) {
		return std::nullopt;
	}
	return bin;
}

[[nodiscard]] std::string ShellQuote(const std::string& value)
{
	std::string quoted = "'";
	for (const char ch : value) {
		if (ch == '\'') {
			quoted += "'\\''";
		} else {
			quoted += ch;
		}
	}
	quoted += '\'';
	return quoted;
}

struct CaptureCommandResult
{
	int exitCode = -1;
	std::string combinedOutput;
};

[[nodiscard]] CaptureCommandResult RunCaptureCommand(const std::vector<std::string>& args)
{
	std::ostringstream command;
	for (std::size_t i = 0; i < args.size(); ++i) {
		if (i > 0) {
			command << ' ';
		}
		command << ShellQuote(args[i]);
	}

	CaptureCommandResult result{};
	FILE* pipe = popen((command.str() + " 2>&1").c_str(), "r");
	if (pipe == nullptr) {
		return result;
	}

	std::array<char, 512> buffer{};
	while (fgets(buffer.data(), static_cast<int>(buffer.size()), pipe) != nullptr) {
		result.combinedOutput += buffer.data();
	}
	result.exitCode = pclose(pipe);
	if (result.exitCode != -1 && WIFEXITED(result.exitCode)) {
		result.exitCode = WEXITSTATUS(result.exitCode);
	}
	return result;
}

[[nodiscard]] std::optional<uint64_t> ParseUint64Field(const std::string& output, const std::string& key)
{
	const auto pos = output.find(key);
	if (pos == std::string::npos) {
		return std::nullopt;
	}
	const auto start = output.find_first_not_of(" \t", pos + key.size());
	if (start == std::string::npos) {
		return std::nullopt;
	}
	const auto end = output.find_first_of("\r\n", start);
	const auto field = output.substr(start, end == std::string::npos ? std::string::npos : end - start);
	try {
		return std::stoull(field);
	} catch (...) {
		return std::nullopt;
	}
}

[[nodiscard]] std::optional<double> ParseDoubleField(const std::string& output, const std::string& key)
{
	const auto pos = output.find(key);
	if (pos == std::string::npos) {
		return std::nullopt;
	}
	const auto start = output.find_first_not_of(" \t", pos + key.size());
	if (start == std::string::npos) {
		return std::nullopt;
	}
	const auto end = output.find_first_of("\r\n", start);
	const auto field = output.substr(start, end == std::string::npos ? std::string::npos : end - start);
	if (field.find("unavailable") != std::string::npos) {
		return std::nullopt;
	}
	try {
		return std::stod(field);
	} catch (...) {
		return std::nullopt;
	}
}

struct FrameCsvGpuStats
{
	std::size_t dataRows = 0;
	std::size_t gpuLoadRows = 0;
	std::size_t gpuCoreClockRows = 0;
	double maxGpuLoad = 0.0;
	double maxGpuCoreClockMhz = 0.0;
	bool foundGpuUtilizationColumn = false;
	bool foundGpuFrequencyColumn = false;
};

[[nodiscard]] std::vector<std::string> SplitCsvLine(const std::string& line)
{
	std::vector<std::string> fields;
	std::string field;
	for (const char ch : line) {
		if (ch == ',') {
			fields.push_back(field);
			field.clear();
		} else {
			field += ch;
		}
	}
	fields.push_back(field);
	return fields;
}

[[nodiscard]] std::optional<std::size_t> FindCsvColumnIndex(const std::vector<std::string>& headerFields,
															const std::string& columnName)
{
	for (std::size_t i = 0; i < headerFields.size(); ++i) {
		if (headerFields[i] == columnName) {
			return i;
		}
	}
	return std::nullopt;
}

[[nodiscard]] FrameCsvGpuStats AnalyzeFrameCsvGpuColumns(const std::filesystem::path& csvPath)
{
	FrameCsvGpuStats stats{};
	std::ifstream file(csvPath);
	if (!file) {
		return stats;
	}

	std::string line;
	std::optional<std::size_t> gpuUtilIndex;
	std::optional<std::size_t> gpuFrequencyIndex;
	while (std::getline(file, line)) {
		if (line.empty() || line[0] == '#') {
			continue;
		}
		if (!gpuUtilIndex.has_value()) {
			const auto headerFields = SplitCsvLine(line);
			if (FindCsvColumnIndex(headerFields, "SwapChainAddress") == std::nullopt) {
				continue;
			}
			gpuUtilIndex = FindCsvColumnIndex(headerFields, "GPUUtilization");
			gpuFrequencyIndex = FindCsvColumnIndex(headerFields, "GPUFrequency");
			stats.foundGpuUtilizationColumn = gpuUtilIndex.has_value();
			stats.foundGpuFrequencyColumn = gpuFrequencyIndex.has_value();
			continue;
		}

		++stats.dataRows;
		const auto fields = SplitCsvLine(line);
		if (gpuUtilIndex.has_value() && *gpuUtilIndex < fields.size() && !fields[*gpuUtilIndex].empty()) {
			++stats.gpuLoadRows;
			try {
				stats.maxGpuLoad = std::max(stats.maxGpuLoad, std::stod(fields[*gpuUtilIndex]));
			} catch (...) {
			}
		}
		if (gpuFrequencyIndex.has_value() && *gpuFrequencyIndex < fields.size() &&
			!fields[*gpuFrequencyIndex].empty()) {
			++stats.gpuCoreClockRows;
			try {
				stats.maxGpuCoreClockMhz = std::max(stats.maxGpuCoreClockMhz, std::stod(fields[*gpuFrequencyIndex]));
			} catch (...) {
			}
		}
	}
	return stats;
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
	REQUIRE(gm.has_value());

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
}

TEST_CASE("gravitymark telemetry in frame csv reports intel gpu load and core clock",
		  "[integration][gravitymark][telemetry]")
{
	REQUIRE(HasGraphicalSession());
	const auto gm = GravityMarkBinary();
	REQUIRE(gm.has_value());

	const std::filesystem::path vklayerDir = std::filesystem::path(PMON_PRESENTMON_EXE).parent_path() / "vklayer";
	REQUIRE(std::filesystem::exists(vklayerDir / "libpmon_vulkan_layer.so"));
	REQUIRE(std::filesystem::exists(vklayerDir / "VkLayer_PresentMon.json"));
	const std::filesystem::path benchmarkScript =
		std::filesystem::path(PMON_SOURCE_DIR) / "scripts" / "run-gravitymark-vk-benchmark.sh";
	REQUIRE(std::filesystem::exists(benchmarkScript));

	const std::vector<std::string> cmd{PMON_PRESENTMON_EXE, "--duration", kTelemetryCaptureDurationSeconds, "--",
									   benchmarkScript.string()};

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

	const auto stats = AnalyzeFrameCsvGpuColumns(resolvedFrames);
	INFO("frame rows=" << stats.dataRows << " gpu_load_rows=" << stats.gpuLoadRows
					   << " gpu_core_clock_rows=" << stats.gpuCoreClockRows);
	REQUIRE(stats.foundGpuUtilizationColumn);
	REQUIRE(stats.foundGpuFrequencyColumn);
	REQUIRE(stats.dataRows > kMinFrameCsvRows);
	REQUIRE(stats.gpuLoadRows > kMinFrameCsvGpuMetricRows);
	REQUIRE(stats.maxGpuLoad > 20.0);
	REQUIRE(stats.gpuCoreClockRows > kMinFrameCsvGpuMetricRows);
	REQUIRE(stats.maxGpuCoreClockMhz > 500.0);

	const auto cpuPowerMean = ParseDoubleField(run.combinedOutput, "cpu_power_w_avg:");
	if (cpuPowerMean.has_value()) {
		REQUIRE(*cpuPowerMean > 5.0);
	} else if (access("/sys/class/powercap/intel-rapl/intel-rapl:0/energy_uj", R_OK) == 0) {
		FAIL("RAPL energy_uj is readable but capture reported no cpu_power_w_avg");
	}
}
