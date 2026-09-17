// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <catch2/catch_test_macros.hpp>

#include <fcntl.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>

#include <chrono>
#include <thread>
#include <unistd.h>

#ifndef PMON_PRESENTMON_EXE
#define PMON_PRESENTMON_EXE "presentmon"
#endif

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
