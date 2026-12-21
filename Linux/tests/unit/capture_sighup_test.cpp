// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <catch2/catch_test_macros.hpp>

#include "SteamProcess.h"

#include <fcntl.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <thread>
#include <unistd.h>

#ifndef PMON_PRESENTMON_EXE
#define PMON_PRESENTMON_EXE "presentmon"
#endif

namespace fs = std::filesystem;

namespace {
void TerminatePresentMonChild(const pid_t child)
{
	int status = 0;
	(void)kill(child, SIGKILL);
	REQUIRE(waitpid(child, &status, 0) == child);
}
} // namespace

TEST_CASE("SIGHUP in direct mode does not stop capture session early", "[unit][ci][capture]")
{
	const pid_t child = fork();
	REQUIRE(child >= 0);
	if (child == 0) {
		const int nullFd = open("/dev/null", O_WRONLY);
		if (nullFd >= 0) {
			(void)dup2(nullFd, STDOUT_FILENO);
			(void)dup2(nullFd, STDERR_FILENO);
			(void)close(nullFd);
		}
		(void)setenv("PMON_TEST_ALLOW_EMPTY_CAPTURE", "1", 1);
		execl(PMON_PRESENTMON_EXE, PMON_PRESENTMON_EXE, "--duration", "30", "--", "/bin/sleep", "2",
			  static_cast<char*>(nullptr));
		_exit(127);
	}

	std::this_thread::sleep_for(std::chrono::milliseconds(400));
	REQUIRE(kill(child, SIGHUP) == 0);
	std::this_thread::sleep_for(std::chrono::milliseconds(300));

	int status = 0;
	REQUIRE(waitpid(child, &status, WNOHANG) == 0);

	TerminatePresentMonChild(child);
}

TEST_CASE("SIGINT exits Steam mode while waiting for a presenter", "[unit][ci][capture][steam]")
{
	// presentmon --steam refuses to start while a real Steam client runs, so the test cannot run on such a host.
	if (pmon::lin::ses::IsSteamClientRunning()) {
		SKIP("a real Steam client is running; presentmon --steam refuses to start");
	}
	const fs::path tmpDir =
		fs::temp_directory_path() / ("pmon_steam_sigint_test_" + std::to_string((long long)getpid()));
	const fs::path fakeBinDir = tmpDir / "bin";
	const fs::path fakeSteamPath = fakeBinDir / "steam";
	const fs::path logPath = tmpDir / "presentmon.log";
	std::error_code ec;
	fs::remove_all(tmpDir, ec);
	fs::create_directories(fakeBinDir, ec);
	REQUIRE_FALSE(ec);
	{
		std::ofstream fakeSteam(fakeSteamPath);
		REQUIRE(fakeSteam.is_open());
		fakeSteam << "#!/bin/sh\nexec /bin/sleep 300\n";
	}
	fs::permissions(fakeSteamPath, fs::perms::owner_all, fs::perm_options::replace, ec);
	REQUIRE_FALSE(ec);

	const pid_t child = fork();
	REQUIRE(child >= 0);
	if (child == 0) {
		const int logFd = open(logPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
		if (logFd >= 0) {
			(void)dup2(logFd, STDOUT_FILENO);
			(void)dup2(logFd, STDERR_FILENO);
			(void)close(logFd);
		}
		const char* currentPath = std::getenv("PATH");
		const std::string pathValue =
			fakeBinDir.string() + ":" + (currentPath == nullptr ? std::string{} : std::string{currentPath});
		(void)setenv("PATH", pathValue.c_str(), 1);
		(void)setenv("PMON_TEST_ALLOW_EMPTY_CAPTURE", "1", 1);
		execl(PMON_PRESENTMON_EXE, PMON_PRESENTMON_EXE, "--steam", static_cast<char*>(nullptr));
		_exit(127);
	}

	const auto readLog = [&logPath] {
		std::ifstream log(logPath);
		return std::string{std::istreambuf_iterator<char>{log}, std::istreambuf_iterator<char>{}};
	};
	bool presenterWaitReady = false;
	for (int i = 0; i < 100; ++i) {
		if (readLog().contains("capture session: waiting for presenter")) {
			presenterWaitReady = true;
			break;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(25));
	}
	if (!presenterWaitReady) {
		TerminatePresentMonChild(child);
	}
	REQUIRE(presenterWaitReady);

	REQUIRE(kill(child, SIGINT) == 0);
	int status = 0;
	bool exited = false;
	for (int i = 0; i < 100; ++i) {
		if (waitpid(child, &status, WNOHANG) == child) {
			exited = true;
			break;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(25));
	}
	if (!exited) {
		TerminatePresentMonChild(child);
	}

	INFO(readLog());
	REQUIRE(exited);
	REQUIRE(WIFEXITED(status));
	REQUIRE(WEXITSTATUS(status) == 0);
	REQUIRE(readLog().contains("capture session: exiting after 0 workload capture(s)"));

	fs::remove_all(tmpDir, ec);
}
