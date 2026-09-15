// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "WorkloadAutokill.h"

#include <catch2/catch_test_macros.hpp>

#include <csignal>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

namespace ses = pmon::lin::ses;

namespace {
[[nodiscard]] int RunAutokillWitness_()
{
	const pid_t child = fork();
	if (child < 0) {
		return 1;
	}
	if (child == 0) {
		pause();
		_exit(0);
	}

	ses::AutokillPresentWorkload(static_cast<int>(child), static_cast<int>(child) + 999);

	int status = 0;
	const pid_t waited = waitpid(child, &status, 0);
	if (waited != child) {
		return 2;
	}
	if (!WIFSIGNALED(status) || WTERMSIG(status) != SIGTERM) {
		return 3;
	}
	return 0;
}
} // namespace

TEST_CASE("autokill SIGTERM stops live workload pid", "[unit][capture]")
{
	const pid_t witness = fork();
	REQUIRE(witness >= 0);
	if (witness == 0) {
		_exit(RunAutokillWitness_());
	}

	int status = 0;
	REQUIRE(waitpid(witness, &status, 0) == witness);
	REQUIRE(WIFEXITED(status));
	REQUIRE(WEXITSTATUS(status) == 0);
}

TEST_CASE("autokill no-op for invalid or dead workload pid", "[unit][capture]")
{
	REQUIRE_NOTHROW(ses::AutokillPresentWorkload(0, 1));
	REQUIRE_NOTHROW(ses::AutokillPresentWorkload(-1, 1));
	REQUIRE_NOTHROW(ses::AutokillPresentWorkload(99999999, 1));
}
