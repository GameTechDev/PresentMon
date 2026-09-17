// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <catch2/catch_test_macros.hpp>

#include <fcntl.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>

#include <chrono>
#include <filesystem>
#include <string>
#include <system_error>
#include <thread>
#include <unistd.h>

#ifndef PMON_PRESENTMON_EXE
#define PMON_PRESENTMON_EXE "presentmon"
#endif

namespace fs = std::filesystem;

TEST_CASE("signal toggle writes numbered segment outputs", "[unit][ci][capture]")
{
	const auto tmpDir = fs::temp_directory_path() / "pmon_signal_toggle_test";
	std::error_code ec;
	fs::remove_all(tmpDir, ec);
	fs::create_directories(tmpDir, ec);
	REQUIRE_FALSE(ec);

	const std::string outPrefix = (tmpDir / "segtest").string();
	const std::string framesPath = outPrefix + "_001_frames.csv";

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
		execl(PMON_PRESENTMON_EXE, PMON_PRESENTMON_EXE, "--capture-signals", "--outname", outPrefix.c_str(), "--",
			  "/bin/sleep", "300", static_cast<char*>(nullptr));
		_exit(127);
	}

	std::this_thread::sleep_for(std::chrono::milliseconds(250));
	REQUIRE(kill(child, SIGUSR1) == 0);
	std::this_thread::sleep_for(std::chrono::milliseconds(150));
	REQUIRE(kill(child, SIGUSR1) == 0);
	std::this_thread::sleep_for(std::chrono::milliseconds(150));

	REQUIRE(fs::exists(framesPath));

	REQUIRE(kill(child, SIGKILL) == 0);
	int status = 0;
	REQUIRE(waitpid(child, &status, 0) == child);

	fs::remove_all(tmpDir, ec);
}
