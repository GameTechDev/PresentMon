// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <catch2/catch_test_macros.hpp>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#ifndef PMON_PRESENTMON_EXE
#define PMON_PRESENTMON_EXE "presentmon"
#endif

#ifndef PMON_VERSION_BASE
#define PMON_VERSION_BASE "0.0.0"
#endif

namespace {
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

struct CommandResult
{
	int exitCode = -1;
	std::string combinedOutput;
};

[[nodiscard]] CommandResult RunCommand(const std::vector<std::string>& args)
{
	std::ostringstream command;
	for (std::size_t i = 0; i < args.size(); ++i) {
		if (i > 0) {
			command << ' ';
		}
		command << ShellQuote(args[i]);
	}
	command << " 2>&1";

	FILE* pipe = popen(command.str().c_str(), "r");
	REQUIRE(pipe != nullptr);
	std::string output;
	std::array<char, 512> buffer{};
	while (fgets(buffer.data(), static_cast<int>(buffer.size()), pipe) != nullptr) {
		output += buffer.data();
	}
	const int status = pclose(pipe);
	CommandResult result{};
	result.exitCode = status;
	result.combinedOutput = std::move(output);
	return result;
}

CommandResult RunPresentMonVersion() { return RunCommand({PMON_PRESENTMON_EXE, "--version"}); }
} // namespace

TEST_CASE("presentmon --version exits zero with version metadata", "[unit][ci][cli][version]")
{
	const CommandResult run = RunPresentMonVersion();
	REQUIRE(run.exitCode == 0);
	REQUIRE(run.combinedOutput.find("presentmon ") != std::string::npos);
	REQUIRE(run.combinedOutput.find(PMON_VERSION_BASE) != std::string::npos);
	REQUIRE(run.combinedOutput.find("commit:") != std::string::npos);
	REQUIRE(run.combinedOutput.find("built:") != std::string::npos);
	REQUIRE(run.combinedOutput.find("compiler:") != std::string::npos);
	REQUIRE(run.combinedOutput.find("target:") != std::string::npos);
}

TEST_CASE("presentmon -V matches --version", "[unit][ci][cli][version]")
{
	const CommandResult longFlag = RunPresentMonVersion();
	const CommandResult shortFlag = RunCommand({PMON_PRESENTMON_EXE, "-V"});
	REQUIRE(longFlag.exitCode == 0);
	REQUIRE(shortFlag.exitCode == 0);
	REQUIRE(longFlag.combinedOutput == shortFlag.combinedOutput);
}

TEST_CASE("presentmon list-streams prints catalog", "[unit][cli][list-streams]")
{
	const CommandResult run = RunCommand({PMON_PRESENTMON_EXE, "list-streams"});
	REQUIRE(run.exitCode == 0);
	REQUIRE(run.combinedOutput.find("#cpu_util_percent") != std::string::npos);
	REQUIRE(run.combinedOutput.find("#present_start_ms") == std::string::npos);
}

TEST_CASE("presentmon list-streams --show-private includes private streams", "[unit][cli][list-streams]")
{
	const CommandResult run = RunCommand({PMON_PRESENTMON_EXE, "list-streams", "--show-private"});
	REQUIRE(run.exitCode == 0);
	REQUIRE(run.combinedOutput.find("#present_start_ms") != std::string::npos);
	REQUIRE(run.combinedOutput.find("visibility") != std::string::npos);
}

TEST_CASE("presentmon list-streams --csv writes file without stdout table", "[unit][cli][list-streams]")
{
	const std::filesystem::path csvPath = std::filesystem::temp_directory_path() / "presentmon_list_streams_test.csv";
	std::filesystem::remove(csvPath);
	const CommandResult run = RunCommand({PMON_PRESENTMON_EXE, "list-streams", "--csv", csvPath.string()});
	REQUIRE(run.exitCode == 0);
	REQUIRE(run.combinedOutput.find("catalog_id") == std::string::npos);
	REQUIRE(run.combinedOutput.find("#present_start_ms") == std::string::npos);
	std::ifstream file(csvPath);
	REQUIRE(file.is_open());
	std::string fileText((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
	REQUIRE(fileText.starts_with("catalog_id,csv_column"));
	REQUIRE(fileText.find("#present_start_ms") == std::string::npos);
	REQUIRE(fileText.find(",visibility,") == std::string::npos);
	std::filesystem::remove(csvPath);
}

TEST_CASE("presentmon list-streams --csv --show-private writes private rows", "[unit][cli][list-streams]")
{
	const std::filesystem::path csvPath =
		std::filesystem::temp_directory_path() / "presentmon_list_streams_private_test.csv";
	std::filesystem::remove(csvPath);
	const CommandResult run =
		RunCommand({PMON_PRESENTMON_EXE, "list-streams", "--show-private", "--csv", csvPath.string()});
	REQUIRE(run.exitCode == 0);
	std::ifstream file(csvPath);
	REQUIRE(file.is_open());
	std::string fileText((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
	REQUIRE(fileText.find("#present_start_ms") != std::string::npos);
	REQUIRE(fileText.find(",visibility,") != std::string::npos);
	std::filesystem::remove(csvPath);
}
