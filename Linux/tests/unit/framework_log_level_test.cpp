// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

// Framework log level gating for framework.describe. The framework reads its log destination and level once per
// process, so each case runs its device creation in a child process that starts with the environment already set.

#include "VulkanFakeChain.h"

#include <VulkanLayerCore/HookSet.h>
#include <VulkanLayerCore/IVulkanAdapter.h>

#include <catch2/catch_test_macros.hpp>

#include <sys/wait.h>
#include <unistd.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

using namespace vlaytest;

namespace {
/// Name of the hidden case the child process runs.
constexpr const char* kLevelChildCase = "framework log level child process";
/// Program the child process starts from (any name; Catch reads only its arguments).
constexpr const char* kLevelProgramName = "presentmon_linux_unit_tests";

/// Adapter with no hooks: the device creation runs through the layer as it does with a real adapter set.
class NoHookAdapter final : public vlay::IVulkanAdapter
{
public:
	[[nodiscard]] std::string Name() const override { return "no-hook"; }
	void Subscribe(vlay::HookSet&) override {}
};

/// Runs the child case in a fresh process that writes the framework log to `logPath` as JSONL at `level`. Returns the
/// child's exit status, or -1 when it did not exit normally.
int RunLevelChild(const std::filesystem::path& logPath, const std::string& level)
{
	std::string program = kLevelProgramName;
	std::string caseName = kLevelChildCase;
	char* const argv[] = {program.data(), caseName.data(), nullptr};
	const std::string logText = logPath.string();
	const pid_t pid = fork();
	if (pid < 0) {
		return -1;
	}
	if (pid == 0) {
		setenv("PMON_FRAMEWORK_LOG", logText.c_str(), 1);
		setenv("PMON_FRAMEWORK_LOG_LEVEL", level.c_str(), 1);
		setenv("PMON_FRAMEWORK_LOG_FORMAT", "jsonl", 1);
		execv("/proc/self/exe", argv);
		_exit(127);
	}
	int status = 0;
	if (waitpid(pid, &status, 0) != pid || !WIFEXITED(status)) {
		return -1;
	}
	return WEXITSTATUS(status);
}

/// Every line of the file at `path`, without the newline.
std::vector<std::string> ReadLines(const std::filesystem::path& path)
{
	std::vector<std::string> lines;
	std::ifstream in(path);
	std::string line;
	while (std::getline(in, line)) {
		lines.push_back(line);
	}
	return lines;
}

/// Number of JSONL records that contain every needle in `needles`.
std::size_t CountRecords(const std::vector<std::string>& lines, const std::vector<std::string_view>& needles)
{
	std::size_t count = 0;
	for (const std::string& line : lines) {
		bool all = true;
		for (const std::string_view needle : needles) {
			if (line.find(needle) == std::string::npos) {
				all = false;
				break;
			}
		}
		if (all) {
			++count;
		}
	}
	return count;
}
} // namespace

// Hidden: run only by the parent cases below, in a process whose framework log environment is already set.
TEST_CASE("framework log level child process", "[.][framework-log-level-child]")
{
	FakeDriver driver;
	Install(std::make_unique<NoHookAdapter>());
	FakeChain chain(driver);
	const VkPhysicalDevice physicalDevice = chain.CreateInstance();
	const VkDevice device = chain.CreateDevice(physicalDevice);
	FakeChain::DestroyDevice(device);
	chain.DestroyInstance();
}

TEST_CASE("framework.describe is absent from an info-level framework log", "[unit][ci][vlay][framework-log-level]")
{
	const std::filesystem::path logPath = std::filesystem::temp_directory_path() /
										  ("pmon-framework-log-level-info-" + std::to_string(getpid()) + ".jsonl");
	std::filesystem::remove(logPath);
	const int status = RunLevelChild(logPath, "info");
	const std::vector<std::string> lines = ReadLines(logPath);
	INFO("child status " << status << ", log " << logPath << " with " << lines.size() << " lines");
	std::filesystem::remove(logPath);

	REQUIRE(status == 0);
	// The log is live at info (the device creation event is info), so the absence below is not an empty file.
	CHECK(CountRecords(lines, {"\"event\":\"ctx.observed\""}) >= 1);
	CHECK(CountRecords(lines, {"\"event\":\"framework.describe\""}) == 0);
}

TEST_CASE("framework.describe is logged at debug for each device creation", "[unit][ci][vlay][framework-log-level]")
{
	const std::filesystem::path logPath = std::filesystem::temp_directory_path() /
										  ("pmon-framework-log-level-debug-" + std::to_string(getpid()) + ".jsonl");
	std::filesystem::remove(logPath);
	const int status = RunLevelChild(logPath, "debug");
	const std::vector<std::string> lines = ReadLines(logPath);
	INFO("child status " << status << ", log " << logPath << " with " << lines.size() << " lines");
	std::filesystem::remove(logPath);

	REQUIRE(status == 0);
	CHECK(CountRecords(lines, {"\"event\":\"framework.describe\"", "\"reason\":\"device_created\""}) == 1);
}
