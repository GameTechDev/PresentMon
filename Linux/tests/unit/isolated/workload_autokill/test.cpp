// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "WorkloadAutokill.h"

#include <catch2/catch_test_macros.hpp>

#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

namespace ses = pmon::lin::ses;

namespace {
[[nodiscard]] bool ChildProcessAlive_(pid_t pid) { return pid > 0 && kill(pid, 0) == 0; }

[[nodiscard]] int RunAutokillWitness_()
{
	const pid_t child = fork();
	if (child < 0) {
		return 1;
	}
	if (child == 0) {
		execl("/bin/sleep", "sleep", "3600", static_cast<char*>(nullptr));
		_exit(127);
	}

	if (!ChildProcessAlive_(child)) {
		return 4;
	}

	ses::AutokillPresentWorkload(static_cast<int>(child), static_cast<int>(child) + 999);

	int status = 0;
	pid_t waited = 0;
	for (int attempt = 0; attempt < 100; ++attempt) {
		waited = waitpid(child, &status, WNOHANG);
		if (waited == child) {
			break;
		}
		if (waited < 0) {
			return 2;
		}
		(void)usleep(10000);
	}
	if (waited != child) {
		(void)kill(child, SIGKILL);
		(void)waitpid(child, &status, 0);
		return 2;
	}
	if (!WIFSIGNALED(status) || WTERMSIG(status) != SIGTERM) {
		return 3;
	}
	return 0;
}
} // namespace

TEST_CASE("autokill SIGTERM stops live workload pid", "[unit][ci][capture]")
{
	const int witnessExit = RunAutokillWitness_();
	INFO("RunAutokillWitness_ exit code: " << witnessExit);
	REQUIRE(witnessExit == 0);
}

TEST_CASE("autokill no-op for invalid or dead workload pid", "[unit][ci][capture]")
{
	REQUIRE_NOTHROW(ses::AutokillPresentWorkload(0, 1));
	REQUIRE_NOTHROW(ses::AutokillPresentWorkload(-1, 1));
	REQUIRE_NOTHROW(ses::AutokillPresentWorkload(99999999, 1));
}
