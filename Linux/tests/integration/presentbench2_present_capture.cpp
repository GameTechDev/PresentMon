// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "CaptureTestUtil.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_message.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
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

/// Parses and returns the last segment.ipc event from a recorder JSONL log.
[[nodiscard]] std::optional<nlohmann::json> ParseLastSegmentIpcEvent_(const std::filesystem::path& path)
{
	std::ifstream file(path);
	if (!file) {
		return std::nullopt;
	}

	std::optional<nlohmann::json> lastEvent;
	for (std::string line; std::getline(file, line);) {
		if (line.empty()) {
			continue;
		}
		auto event = nlohmann::json::parse(line);
		if (event.value("event", std::string{}) == "segment.ipc") {
			lastEvent = std::move(event);
		}
	}
	return lastEvent;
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
	const ScopedFileRemoval recorderLog(outputStem.string() + "_recorder.jsonl");

	const std::vector<std::string> cmd{
		PMON_PRESENTMON_EXE,
		"--duration",
		kBasicCaptureDurationSeconds,
		"--log",
		recorderLog.GetPath().string(),
		"--log-format",
		"jsonl",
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

	const auto ipcEvent = ParseLastSegmentIpcEvent_(recorderLog.GetPath());
	REQUIRE(ipcEvent.has_value());
	// compare-captures.py trusts only the event severity, so a healthy capture must report info.
	REQUIRE(ipcEvent->at("severity") == "info");
	const auto& ipcFields = ipcEvent->at("fields");
	REQUIRE(ipcFields.at("frame_connections") >= 1);
	REQUIRE(ipcFields.at("layer_reported_drops") == 0);
	REQUIRE(ipcFields.at("sequence_gaps") == 0);
}

TEST_CASE("presentbench2 xcb present capture end-to-end", "[integration][presentbench2][xcb]")
{
	if (!HasXcbSession()) {
		SKIP("DISPLAY is unavailable");
	}
	REQUIRE(std::filesystem::exists(PresentBench2Binary()));
	const auto outputStem = PrepareCaptureStem("xcb");
	const ScopedFileRemoval recorderLog(outputStem.string() + "_recorder.jsonl");

	const std::vector<std::string> cmd{
		PMON_PRESENTMON_EXE,
		"--duration",
		kBasicCaptureDurationSeconds,
		"--log",
		recorderLog.GetPath().string(),
		"--log-format",
		"jsonl",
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

	const auto ipcEvent = ParseLastSegmentIpcEvent_(recorderLog.GetPath());
	REQUIRE(ipcEvent.has_value());
	// compare-captures.py trusts only the event severity, so a healthy capture must report info.
	REQUIRE(ipcEvent->at("severity") == "info");
	const auto& ipcFields = ipcEvent->at("fields");
	REQUIRE(ipcFields.at("frame_connections") >= 1);
	REQUIRE(ipcFields.at("layer_reported_drops") == 0);
	REQUIRE(ipcFields.at("sequence_gaps") == 0);
}

#ifdef PMON_MISMATCH_LAYER_DIR
TEST_CASE("presentbench2 with an injection runtime from another build is rejected with a clear cause",
		  "[integration][presentbench2][ipc]")
{
	REQUIRE(HasGraphicalSession());
	REQUIRE(std::filesystem::exists(PresentBench2Binary()));
	const std::filesystem::path mismatchDir(PMON_MISMATCH_LAYER_DIR);
	REQUIRE(std::filesystem::exists(mismatchDir / "libpmon_vulkan_layer.so"));
	const auto outputStem = PrepareCaptureStem("build-mismatch");
	const ScopedFileRemoval frameworkLog(outputStem.string() + "_framework.log");

	const std::vector<std::string> cmd{
		PMON_PRESENTMON_EXE,
		"--duration",
		"2",
		"--framework-path",
		mismatchDir.string(),
		"--framework-log",
		frameworkLog.GetPath().string(),
		"--outname",
		outputStem.string(),
		"--",
		PresentBench2Binary().string(),
		"--wsi",
		"auto",
		"--frame-sleep",
		"8",
		"--duration-s",
		"3",
	};
	const auto run = RunCaptureCommand(cmd);
	INFO(run.combinedOutput);
	REQUIRE(run.exitCode == 1);
	REQUIRE(run.combinedOutput.find("status=build_mismatch") != std::string::npos);
	REQUIRE(run.combinedOutput.find("graphics runtime connection(s) from another build") != std::string::npos);
	REQUIRE(run.combinedOutput.find("SIGTERM supervisor") == std::string::npos);

	const auto frameworkText = ReadTextFile(frameworkLog.GetPath());
	REQUIRE(frameworkText.has_value());
	INFO(*frameworkText);
	REQUIRE(frameworkText->find("recorder rejected the frame channel (build_mismatch)") != std::string::npos);
	REQUIRE(frameworkText->find("frame channel rejected") != std::string::npos);
}
#endif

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
	// The summary frame count is the CSV row count: rows without a between-presents interval (a swap
	// chain's first present inside the recording window) are omitted from both.
	const std::size_t csvRows = CountCsvDataRows(expectedFrames);
	REQUIRE(csvRows == *frames);
}

// XCB/Xwayland advertises immediate. Wayland auto on Mutter does not, and
// PresentBench2 then falls back to FIFO, which this assertion will not score.
TEST_CASE("presentbench2 frame pacing near target interval", "[integration][presentbench2][pacing][xcb]")
{
	if (!HasXcbSession()) {
		SKIP("DISPLAY is unavailable");
	}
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
		"xcb",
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

TEST_CASE("presentbench2 overlay draws in-process and receives recorder telemetry",
		  "[integration][presentbench2][wayland][overlay]")
{
	REQUIRE(HasGraphicalSession());
	REQUIRE(std::filesystem::exists(PresentBench2Binary()));
	const auto outputStem = PrepareCaptureStem("overlay");
	const std::string frameworkLogPath = outputStem.string() + "_framework.log";
	std::error_code ec;
	std::filesystem::remove(frameworkLogPath, ec);

	const std::vector<std::string> cmd{
		PMON_PRESENTMON_EXE,
		"--overlay",
		"--duration",
		kBasicCaptureDurationSeconds,
		"--framework-log",
		frameworkLogPath,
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
		"--gpu-load",
		"50000",
	};
	const auto run = RunCaptureCommand(cmd);
	INFO(run.combinedOutput);
	REQUIRE(run.exitCode == 0);

	// Measurement is unaffected by the overlay feature sharing the layer.
	const auto frames = ParseUint64Field(run.combinedOutput, "frames:");
	REQUIRE(frames.has_value());
	REQUIRE(*frames > kMinSummaryFrames);
	const std::filesystem::path expectedFrames = outputStem.string() + "_frames.csv";
	REQUIRE(std::filesystem::exists(expectedFrames));
	REQUIRE(EveryFrameCsvColumnHasSample(expectedFrames));

	// Recorder side: overlay recorder bound streams and delivered series points to the presenter.
	REQUIRE(run.combinedOutput.find("overlay recorder: ") != std::string::npos);
	REQUIRE(run.combinedOutput.find("overlay channel: first series points delivered to pid=") != std::string::npos);

	// Layer side: renderer built for the swapchain, frames drawn, series received; no failure path taken.
	std::ifstream frameworkLogFile(frameworkLogPath);
	REQUIRE(frameworkLogFile);
	const std::string frameworkLog((std::istreambuf_iterator<char>(frameworkLogFile)),
								   std::istreambuf_iterator<char>());
	INFO(frameworkLog);
	REQUIRE(frameworkLog.find("module 'overlay' enabled") != std::string::npos);
	REQUIRE(frameworkLog.find("overlay: selected as the locked presenter") != std::string::npos);
	REQUIRE(frameworkLog.find("overlay initialized (swapchain=") != std::string::npos);
	REQUIRE(frameworkLog.find("overlay: first frame drawn") != std::string::npos);
	REQUIRE(frameworkLog.find("overlay channel series points received") != std::string::npos);
	REQUIRE(frameworkLog.find("overlay disabled") == std::string::npos);
	REQUIRE(frameworkLog.find("VK_ERROR") == std::string::npos);
}

TEST_CASE("presentbench2 overlay draws only in the locked presenter; snapshot and dump capture it",
		  "[integration][presentbench2][wayland][overlay][agent]")
{
	REQUIRE(HasGraphicalSession());
	REQUIRE(std::filesystem::exists(PresentBench2Binary()));
	const auto outputStem = PrepareCaptureStem("overlay-locked-only");
	const std::string frameworkLogPath = outputStem.string() + "_framework.log";
	const ScopedFileRemoval recorderLog(outputStem.string() + "_recorder.jsonl");
	const std::filesystem::path bundleDir = outputStem.string() + "_dump";
	const std::filesystem::path snapshotDir = outputStem.string() + "_snapshot";
	std::error_code ec;
	std::filesystem::remove(frameworkLogPath, ec);
	std::filesystem::remove_all(bundleDir, ec);
	std::filesystem::remove_all(snapshotDir, ec);

	// Two presenters under one capture: the first locks; the second loads the layer and the overlay feature
	// but must never be selected. Each instance stops itself so neither outlives the capture. While both run,
	// `presentmon snapshot` (composed image) and `presentmon dump -a` (every section) capture the locked presenter.
	const std::string pb2 = ShellQuote(PresentBench2Binary().string()) +
							" --wsi wayland --width 480 --height 320 --frame-sleep 8 --vk-mode fifo";
	const std::string presentmon = ShellQuote(PMON_PRESENTMON_EXE);
	// Trailing slashes make --outname directories, so the file names carry no prefix. Discovery finds the one capture.
	const std::string snapshot = presentmon + " snapshot --outname " + ShellQuote(snapshotDir.string() + "/");
	const std::string dump = presentmon + " dump -a --outname " + ShellQuote(bundleDir.string() + "/");
	const std::string script =
		pb2 + " --duration-s 10 & sleep 2; " + pb2 + " --duration-s 6 & sleep 3; " + snapshot + "; " + dump + "; wait";
	const std::vector<std::string> cmd{
		PMON_PRESENTMON_EXE,
		"--overlay",
		"--agent-mode",
		"--framework-log",
		frameworkLogPath,
		"--log",
		recorderLog.GetPath().string(),
		"--log-format",
		"jsonl",
		"--outname",
		outputStem.string(),
		"--",
		"/bin/sh",
		"-c",
		script,
	};
	const auto run = RunCaptureCommand(cmd);
	INFO(run.combinedOutput);
	REQUIRE(run.exitCode == 0);
	REQUIRE(run.combinedOutput.find("snapshot ") != std::string::npos);
	REQUIRE_FALSE(std::filesystem::exists(outputStem.string() + "_remote.json"));

	std::ifstream recorderLogFile(recorderLog.GetPath());
	REQUIRE(recorderLogFile);
	const std::string recorderLogText((std::istreambuf_iterator<char>(recorderLogFile)),
									  std::istreambuf_iterator<char>());
	REQUIRE(recorderLogText.find("overlay channel: first series points delivered to pid=") != std::string::npos);

	std::ifstream frameworkLogFile(frameworkLogPath);
	REQUIRE(frameworkLogFile);
	const std::string frameworkLog((std::istreambuf_iterator<char>(frameworkLogFile)),
								   std::istreambuf_iterator<char>());
	INFO(frameworkLog);
	const auto count = [&](const std::string& needle) {
		std::size_t hits = 0;
		for (std::size_t pos = frameworkLog.find(needle); pos != std::string::npos;
			 pos = frameworkLog.find(needle, pos + 1)) {
			++hits;
		}
		return hits;
	};
	REQUIRE(count("PresentMon Vulkan layer loaded") == 2);
	REQUIRE(count("module 'overlay' enabled") == 2);
	REQUIRE(count("overlay channel connected") == 2);
	REQUIRE(count("overlay: selected as the locked presenter") == 1);
	REQUIRE(count("overlay initialized (swapchain=") == 1);
	REQUIRE(count("overlay: first frame drawn") == 1);
	REQUIRE(count("overlay disabled") == 0);

	const auto ipcEvent = ParseLastSegmentIpcEvent_(recorderLog.GetPath());
	REQUIRE(ipcEvent.has_value());
	REQUIRE(ipcEvent->at("severity") == "info");
	const auto& ipcFields = ipcEvent->at("fields");
	REQUIRE(ipcFields.at("frame_connections") == 2);
	REQUIRE(ipcFields.at("overlay_connections") == 2);
	REQUIRE(ipcFields.at("locks") == 1);
	REQUIRE(ipcFields.at("peer_rejected") == 0);
	REQUIRE(ipcFields.at("rejected_protocol") == 0);
	REQUIRE(ipcFields.at("rejected_build") == 0);
	REQUIRE(ipcFields.at("rejected_channel") == 0);
	REQUIRE(ipcFields.at("protocol_errors") == 0);
	REQUIRE(ipcFields.at("layer_reported_drops") == 0);
	REQUIRE(ipcFields.at("sequence_gaps") == 0);
	const auto& framePids = ipcFields.at("frame_pids");
	REQUIRE(framePids.size() == 2);
	for (const auto& framePid : framePids) {
		REQUIRE(framePid.at("presents_ingested") > 0);
	}

	// The snapshot is the composed image alone, with no manifest.
	CHECK(std::filesystem::exists(snapshotDir / "composed.png"));
	CHECK_FALSE(std::filesystem::exists(snapshotDir / "manifest.json"));

	const auto manifestText = ReadTextFile(bundleDir / "manifest.json");
	REQUIRE(manifestText.has_value());
	const nlohmann::json manifest = nlohmann::json::parse(*manifestText);
	CHECK(manifest["schema"] == "pmon.dump");
	CHECK(manifest["partial_failures"] == nlohmann::json::array());
	CHECK(std::filesystem::exists(bundleDir / "ui-tree.json"));
	CHECK(std::filesystem::exists(bundleDir / "metrics.json"));
	CHECK(std::filesystem::exists(bundleDir / "swapchain.png"));
	CHECK(std::filesystem::exists(bundleDir / "overlay.png"));
	CHECK(std::filesystem::exists(bundleDir / "composed.png"));
	std::filesystem::remove_all(bundleDir, ec);
	std::filesystem::remove_all(snapshotDir, ec);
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
