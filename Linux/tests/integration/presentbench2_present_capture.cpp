// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "CaptureTestUtil.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_message.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <system_error>
#include <unistd.h>
#include <vector>

#ifndef PMON_PRESENTMON_EXE
#define PMON_PRESENTMON_EXE "presentmon"
#endif

#ifndef PMON_PRESENTBENCH2_EXE
#define PMON_PRESENTBENCH2_EXE "presentbench2"
#endif

namespace {
using pmon::lin::test::AnalyzeFrameCsvGpuColumns;
using pmon::lin::test::CountCsvDataRows;
using pmon::lin::test::EveryFrameCsvColumnHasSample;
using pmon::lin::test::HasGraphicalSession;
using pmon::lin::test::HasWaylandSession;
using pmon::lin::test::HasXcbSession;
using pmon::lin::test::HeaderHasCompatiblePresentColumns;
using pmon::lin::test::ParseDoubleField;
using pmon::lin::test::ParseUint64Field;
using pmon::lin::test::ReadCsvDoubleColumn;
using pmon::lin::test::RunCaptureCommand;
using pmon::lin::test::ShellQuote;

constexpr const char* kBasicCaptureDurationSeconds = "12";
constexpr const char* kTelemetryCaptureDurationSeconds = "18";
constexpr std::uint64_t kMinSummaryFrames = 25;
constexpr std::size_t kMinFrameCsvRows = 25;
constexpr std::size_t kMinFrameCsvGpuMetricRows = 12;

/// Removes one temporary integration-test file on every exit path.
class ScopedFileRemoval
{
public:
	/// Registers a path for removal when the guard leaves scope.
	explicit ScopedFileRemoval(std::filesystem::path path)
		: path_(std::move(path))
	{}

	/// Removes the registered file, including when Catch skips the test.
	~ScopedFileRemoval()
	{
		std::error_code ec;
		std::filesystem::remove(path_, ec);
	}

	ScopedFileRemoval(const ScopedFileRemoval&) = delete;
	ScopedFileRemoval& operator=(const ScopedFileRemoval&) = delete;

	/// Returns the registered path.
	[[nodiscard]] const std::filesystem::path& GetPath() const { return path_; }
private:
	/// Temporary file removed at scope exit.
	std::filesystem::path path_;
};

[[nodiscard]] std::filesystem::path PresentBench2Binary() { return std::filesystem::path(PMON_PRESENTBENCH2_EXE); }

/// Reads a text file completely, returning an empty optional when it cannot be opened.
[[nodiscard]] std::optional<std::string> ReadTextFile(const std::filesystem::path& path)
{
	std::ifstream file(path);
	if (!file) {
		return std::nullopt;
	}
	return std::string((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
}

/// Extracts an unescaped string value from PresentBench2's flat result JSON.
[[nodiscard]] std::optional<std::string> ParseJsonStringField(const std::string& json, const std::string& key)
{
	const std::string prefix = "\"" + key + "\":\"";
	const auto start = json.find(prefix);
	if (start == std::string::npos) {
		return std::nullopt;
	}
	const auto valueStart = start + prefix.size();
	const auto valueEnd = json.find('"', valueStart);
	if (valueEnd == std::string::npos) {
		return std::nullopt;
	}
	return json.substr(valueStart, valueEnd - valueStart);
}

[[nodiscard]] std::filesystem::path PrepareCaptureStem(const std::string& label)
{
	const auto stem =
		std::filesystem::current_path() / ("presentbench2-" + label + "-" + std::to_string((uint32_t)getpid()));
	std::error_code ec;
	std::filesystem::remove(stem.string() + "_frames.csv", ec);
	std::filesystem::remove(stem.string() + "_summary.txt", ec);
	std::filesystem::remove(stem.string() + ".json", ec);
	return stem;
}
} // namespace

TEST_CASE("presentbench2 wayland present capture end-to-end", "[integration][presentbench2][wayland]")
{
	if (!HasWaylandSession()) {
		SKIP("WAYLAND_DISPLAY is unavailable");
	}
	REQUIRE(std::filesystem::exists(PresentBench2Binary()));
	const std::filesystem::path vklayerDir = std::filesystem::path(PMON_PRESENTMON_EXE).parent_path() / "vklayer";
	REQUIRE(std::filesystem::exists(vklayerDir / "libpmon_vulkan_layer.so"));
	const auto outputStem = PrepareCaptureStem("wayland");

	const std::vector<std::string> cmd{
		PMON_PRESENTMON_EXE,
		"--duration",
		kBasicCaptureDurationSeconds,
		"--outname",
		outputStem.string(),
		"--",
		PresentBench2Binary().string(),
		"--wsi",
		"wayland",
		"--frame-sleep",
		"8",
		"--vk-mode",
		"fifo",
	};
	const auto run = RunCaptureCommand(cmd);
	INFO(run.combinedOutput);
	REQUIRE(run.exitCode == 0);

	const auto frames = ParseUint64Field(run.combinedOutput, "frames:");
	REQUIRE(frames.has_value());
	REQUIRE(*frames > kMinSummaryFrames);

	const std::filesystem::path expectedFrames = outputStem.string() + "_frames.csv";
	std::error_code ec;
	const auto resolvedFrames = std::filesystem::weakly_canonical(expectedFrames, ec);
	REQUIRE_FALSE(ec);
	REQUIRE(std::filesystem::exists(resolvedFrames));
	REQUIRE(EveryFrameCsvColumnHasSample(resolvedFrames));
}

TEST_CASE("presentbench2 xcb present capture end-to-end", "[integration][presentbench2][xcb]")
{
	if (!HasXcbSession()) {
		SKIP("DISPLAY is unavailable");
	}
	REQUIRE(std::filesystem::exists(PresentBench2Binary()));
	const auto outputStem = PrepareCaptureStem("xcb");

	const std::vector<std::string> cmd{
		PMON_PRESENTMON_EXE,
		"--duration",
		kBasicCaptureDurationSeconds,
		"--outname",
		outputStem.string(),
		"--",
		PresentBench2Binary().string(),
		"--wsi",
		"xcb",
		"--frame-sleep",
		"8",
		"--vk-mode",
		"fifo",
	};
	const auto run = RunCaptureCommand(cmd);
	INFO(run.combinedOutput);
	REQUIRE(run.exitCode == 0);

	const auto frames = ParseUint64Field(run.combinedOutput, "frames:");
	REQUIRE(frames.has_value());
	REQUIRE(*frames > kMinSummaryFrames);

	const std::filesystem::path expectedFrames = outputStem.string() + "_frames.csv";
	REQUIRE(std::filesystem::exists(expectedFrames));
	REQUIRE(EveryFrameCsvColumnHasSample(expectedFrames));
}

TEST_CASE("presentbench2 csv row count matches summary frames", "[integration][presentbench2]")
{
	REQUIRE(HasGraphicalSession());
	REQUIRE(std::filesystem::exists(PresentBench2Binary()));
	const auto outputStem = PrepareCaptureStem("row-count");

	const std::vector<std::string> cmd{
		PMON_PRESENTMON_EXE,
		"--duration",
		"8",
		"--outname",
		outputStem.string(),
		"--",
		PresentBench2Binary().string(),
		"--wsi",
		"auto",
		"--frame-sleep",
		"8",
		"--vk-mode",
		"fifo",
	};
	const auto run = RunCaptureCommand(cmd);
	INFO(run.combinedOutput);
	REQUIRE(run.exitCode == 0);

	const auto frames = ParseUint64Field(run.combinedOutput, "frames:");
	REQUIRE(frames.has_value());
	REQUIRE(*frames > 50u);

	const std::filesystem::path expectedFrames = outputStem.string() + "_frames.csv";
	REQUIRE(std::filesystem::exists(expectedFrames));
	// CSV may omit the first present for the swapchain because no frame interval exists yet.
	const std::size_t csvRows = CountCsvDataRows(expectedFrames);
	REQUIRE((csvRows == *frames || csvRows + 1 == *frames));
}

TEST_CASE("presentbench2 frame pacing near target interval", "[integration][presentbench2][pacing]")
{
	REQUIRE(HasGraphicalSession());
	REQUIRE(std::filesystem::exists(PresentBench2Binary()));
	const auto outputStem = PrepareCaptureStem("pacing");
	const ScopedFileRemoval resultFile(outputStem.string() + ".json");

	const std::vector<std::string> cmd{
		PMON_PRESENTMON_EXE,
		"--outname",
		outputStem.string(),
		"--",
		PresentBench2Binary().string(),
		"--wsi",
		"auto",
		"--frame-count",
		"120",
		"--frame-sleep",
		"10",
		"--vk-mode",
		"immediate",
		"--result-json",
		resultFile.GetPath().string(),
	};
	const auto run = RunCaptureCommand(cmd);
	INFO(run.combinedOutput);
	REQUIRE(run.exitCode == 0);

	const auto resultJson = ReadTextFile(resultFile.GetPath());
	REQUIRE(resultJson.has_value());
	const auto effectivePresentMode = ParseJsonStringField(*resultJson, "presentMode");
	REQUIRE(effectivePresentMode.has_value());
	if (*effectivePresentMode != "immediate") {
		SKIP("10 ms pacing requires immediate mode; effective mode is " << *effectivePresentMode);
	}

	const std::filesystem::path expectedFrames = outputStem.string() + "_frames.csv";
	REQUIRE(std::filesystem::exists(expectedFrames));
	auto intervals = ReadCsvDoubleColumn(expectedFrames, "msBetweenPresents");
	REQUIRE(intervals.size() >= 50);
	std::sort(intervals.begin(), intervals.end());
	const double median = intervals[intervals.size() / 2];
	INFO("median msBetweenPresents=" << median);
	REQUIRE(median > 7.0);
	REQUIRE(median < 14.0);
}

TEST_CASE("presentbench2 telemetry gpu load in frame csv", "[integration][presentbench2][telemetry]")
{
	REQUIRE(HasGraphicalSession());
	REQUIRE(std::filesystem::exists(PresentBench2Binary()));
	const auto outputStem = PrepareCaptureStem("telemetry");

	const std::vector<std::string> cmd{
		PMON_PRESENTMON_EXE,
		"--duration",
		kTelemetryCaptureDurationSeconds,
		"--all-columns",
		"--outname",
		outputStem.string(),
		"--",
		PresentBench2Binary().string(),
		"--wsi",
		"auto",
		"--frame-sleep",
		"0",
		"--vk-mode",
		"fifo",
		"--gpu-load",
		"200000",
	};
	const auto run = RunCaptureCommand(cmd);
	INFO(run.combinedOutput);
	REQUIRE(run.exitCode == 0);

	const auto gpuUtilMean = ParseDoubleField(run.combinedOutput, "gpu_util_pct_avg:");
	REQUIRE(gpuUtilMean.has_value());
	REQUIRE(*gpuUtilMean > 20.0);

	const std::filesystem::path expectedFrames = outputStem.string() + "_frames.csv";
	REQUIRE(std::filesystem::exists(expectedFrames));
	REQUIRE(HeaderHasCompatiblePresentColumns(expectedFrames));

	const auto stats = AnalyzeFrameCsvGpuColumns(expectedFrames);
	INFO("frame rows=" << stats.dataRows << " gpu_load_rows=" << stats.gpuLoadRows
					   << " maxGpuLoad=" << stats.maxGpuLoad);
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
}

TEST_CASE("presentbench2 writes completed result JSON", "[integration][presentbench2][result-json]")
{
	REQUIRE(HasGraphicalSession());
	REQUIRE(std::filesystem::exists(PresentBench2Binary()));
	const ScopedFileRemoval resultFile(PrepareCaptureStem("result-json").string() + ".json");

	const std::vector<std::string> cmd{
		PresentBench2Binary().string(), "--wsi", "auto", "--frame-count", "10", "--frame-sleep", "0", "--result-json",
		resultFile.GetPath().string(),
	};
	const auto run = RunCaptureCommand(cmd);
	INFO(run.combinedOutput);
	REQUIRE(run.exitCode == 0);

	const auto resultJson = ReadTextFile(resultFile.GetPath());
	REQUIRE(resultJson.has_value());
	REQUIRE(resultJson->find("\"state\":\"Completed\"") != std::string::npos);
	REQUIRE(resultJson->find("\"appFrames\":10") != std::string::npos);
	REQUIRE(resultJson->find("\"ok\":true") != std::string::npos);
}

TEST_CASE("presentbench2 stdio control responds end-to-end", "[integration][presentbench2][control]")
{
	REQUIRE(HasGraphicalSession());
	REQUIRE(std::filesystem::exists(PresentBench2Binary()));
	const std::string script = "printf '%%ping\\n%%quit\\n' | " + ShellQuote(PresentBench2Binary().string()) +
							   " --wsi auto --enable-stdio-control --frame-count 1000 --frame-sleep 0";
	const auto run = RunCaptureCommand({"/bin/sh", "-c", script});
	INFO(run.combinedOutput);
	REQUIRE(run.exitCode == 0);
	REQUIRE(run.combinedOutput.find("%%{ping-ok}%%") != std::string::npos);
	REQUIRE(run.combinedOutput.find("%%{quit-ok}%%") != std::string::npos);
}
