// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "catch2/catch_message.hpp"
#include <Session/SessionCaptureOutputs.h>

#include <array>
#include <catch2/catch_test_macros.hpp>

#include <cstdio>
#include <sstream>
#include <stdio.h>
#include <stdlib.h>
#include <string>
#include <string_view>
#include <vector>

#ifndef PMON_PRESENTMON_EXE
#define PMON_PRESENTMON_EXE "presentmon"
#endif

namespace ses = pmon::lin::ses;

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

[[nodiscard]] CommandResult RunCommand(const std::vector<std::string>& args,
									   const std::vector<std::pair<std::string, std::string>>& extraEnv = {})
{
	std::ostringstream command;
	if (!extraEnv.empty()) {
		command << "env";
		for (const auto& [key, value] : extraEnv) {
			command << ' ' << key << '=' << ShellQuote(value);
		}
		for (const std::string& arg : args) {
			command << ' ' << ShellQuote(arg);
		}
	} else {
		for (std::size_t i = 0; i < args.size(); ++i) {
			if (i > 0) {
				command << ' ';
			}
			command << ShellQuote(args[i]);
		}
	}

	CommandResult result{};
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

[[nodiscard]] std::vector<std::pair<std::string, std::string>> FastPresentMonTestEnv()
{
	return {{"PMON_TEST_ALLOW_EMPTY_CAPTURE", "1"}};
}

[[nodiscard]] std::vector<std::string> OutputEnvironmentValues(const std::string& output,
													 const std::string_view key)
{
	const std::string prefix = std::string{key} + '=';
	std::vector<std::string> values;
	std::istringstream lines(output);
	for (std::string line; std::getline(lines, line);) {
		if (line.starts_with(prefix)) {
			values.push_back(line.substr(prefix.size()));
		}
	}
	return values;
}

void RequireTimingValidationError(const auto& invoke) { REQUIRE_THROWS_AS(invoke(), ses::SessionError); }
} // namespace

TEST_CASE("ValidateCaptureTimingCli rejects --delay without --duration or --stop", "[unit][ci][cli]")
{
	RequireTimingValidationError(
		[] { ses::ValidateCaptureTimingCli(false, false, false, false, true, std::nullopt, 1.0); });
}

TEST_CASE("ValidateCaptureTimingCli rejects --duration and --stop together", "[unit][ci][cli]")
{
	RequireTimingValidationError(
		[] { ses::ValidateCaptureTimingCli(false, false, true, true, false, 2.0, std::nullopt); });
}

TEST_CASE("ValidateCaptureTimingCli rejects --stop not greater than --delay", "[unit][ci][cli]")
{
	RequireTimingValidationError([] { ses::ValidateCaptureTimingCli(false, false, false, true, true, 3.0, 5.0); });
}

TEST_CASE("ValidateCaptureTimingCli rejects toggle hotkey with timed flags", "[unit][ci][cli]")
{
	RequireTimingValidationError(
		[] { ses::ValidateCaptureTimingCli(true, false, true, false, false, std::nullopt, std::nullopt); });
}

TEST_CASE("ValidateCaptureTimingCli rejects both toggle control flags", "[unit][ci][cli]")
{
	RequireTimingValidationError(
		[] { ses::ValidateCaptureTimingCli(true, true, false, false, false, std::nullopt, std::nullopt); });
}

TEST_CASE("ValidateCaptureTimingCli rejects delay with signal toggle", "[unit][ci][cli]")
{
	RequireTimingValidationError(
		[] { ses::ValidateCaptureTimingCli(false, true, false, false, true, std::nullopt, 1.0); });
}

TEST_CASE("ValidateCaptureTimingCli accepts hotkey and timed stop without conflict", "[unit][ci][cli]")
{
	REQUIRE_NOTHROW(ses::ValidateCaptureTimingCli(true, false, false, false, false, std::nullopt, std::nullopt));
	REQUIRE_NOTHROW(ses::ValidateCaptureTimingCli(false, false, false, true, true, 5.0, 3.0));
}

TEST_CASE("run spawns child and forwards argv after --", "[unit][ci][cli]")
{
	const std::vector<std::string> cmd{PMON_PRESENTMON_EXE, "--delay", "0",	  "--duration", "0.05", "--",
									   "/bin/echo",			"-height", "360", "path_ok"};

	const auto run = RunCommand(cmd, FastPresentMonTestEnv());
	INFO(run.combinedOutput);
	REQUIRE_FALSE(run.combinedOutput.contains("Usage: presentmon [OPTIONS]"));
	REQUIRE(run.combinedOutput.contains("-height 360 path_ok"));
}

TEST_CASE("run replaces and composes injected child environment", "[unit][ci][cli][environment]")
{
	const std::vector<std::string> cmd{
		PMON_PRESENTMON_EXE, "--duration", "0.05", "--", "/usr/bin/env",
	};
	auto environment = FastPresentMonTestEnv();
	environment.emplace_back("LD_LIBRARY_PATH", "/existing/lib");
	environment.emplace_back("VK_LAYER_PATH", "/existing/layers");
	environment.emplace_back("VK_ADD_LAYER_PATH", "/additional/layers");
	environment.emplace_back("VK_INSTANCE_LAYERS", "VK_LAYER_EXISTING:VK_LAYER_PMON_present");
	environment.emplace_back("PMON_IPC_SOCKET", "@stale/socket");

	const auto run = RunCommand(cmd, environment);
	INFO(run.combinedOutput);
	REQUIRE(run.exitCode == 0);

	const auto libraryPaths = OutputEnvironmentValues(run.combinedOutput, "LD_LIBRARY_PATH");
	const auto frameworkPaths = OutputEnvironmentValues(run.combinedOutput, "VK_LAYER_PATH");
	const auto additionalLayerPaths = OutputEnvironmentValues(run.combinedOutput, "VK_ADD_LAYER_PATH");
	const auto instanceLayers = OutputEnvironmentValues(run.combinedOutput, "VK_INSTANCE_LAYERS");
	const auto ipcSockets = OutputEnvironmentValues(run.combinedOutput, "PMON_IPC_SOCKET");

	REQUIRE(libraryPaths.size() == 1);
	REQUIRE(libraryPaths.front().ends_with(":/existing/lib"));
	REQUIRE(frameworkPaths.size() == 1);
	REQUIRE(frameworkPaths.front().ends_with(":/existing/layers"));
	REQUIRE(additionalLayerPaths.size() == 1);
	REQUIRE(additionalLayerPaths.front().ends_with(":/additional/layers"));
	REQUIRE(instanceLayers == std::vector<std::string>{"VK_LAYER_PMON_present:VK_LAYER_EXISTING"});
	REQUIRE(ipcSockets.size() == 1);
	REQUIRE(ipcSockets.front() != "@stale/socket");
}

TEST_CASE("run rejects graphics APIs without an installed injection runtime", "[unit][ci][cli][environment]")
{
	const std::vector<std::string> cmd{
		PMON_PRESENTMON_EXE, "--duration", "0.05", "--graphics-api", "opengl", "--", "/usr/bin/true",
	};
	const auto run = RunCommand(cmd, FastPresentMonTestEnv());
	INFO(run.combinedOutput);
	REQUIRE(run.exitCode == 2);
	REQUIRE(run.combinedOutput.contains("OpenGL injection runtime is not installed"));
}
