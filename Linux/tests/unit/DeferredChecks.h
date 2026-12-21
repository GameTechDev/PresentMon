// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <catch2/catch_test_macros.hpp>

#include <format>
#include <mutex>
#include <string>
#include <vector>

/// Records assertion outcomes from worker threads (IPC IO threads, present loops, async tasks) so the test thread can
/// report them later with Replay().
///
/// Known test framework limitation: Catch2 3.7.1 assertion macros (CHECK, REQUIRE, and the rest) are not thread safe.
/// Only the thread that runs the test case may use them, so worker threads must record through this class instead.
/// The dependency is left unchanged; test code avoids the limitation instead.
namespace pmon::lin::test {
class DeferredChecks
{
public:
	/// Stores one failure when `passed` is false; `expression` and its location name the check in the report.
	/// Safe to call from any thread.
	void Record(const bool passed, const char* expression, const char* file, const int line)
	{
		if (passed) {
			return;
		}
		const std::lock_guard lock(mutex_);
		failures_.push_back(std::format("{}:{}: deferred check failed: {}", file, line, expression));
	}

	/// Reports every stored failure as a Catch2 failure and clears the store. Call only from the test thread.
	void Replay()
	{
		std::vector<std::string> failures;
		{
			const std::lock_guard lock(mutex_);
			failures.swap(failures_);
		}
		for (const std::string& failure : failures) {
			FAIL_CHECK(failure);
		}
	}
private:
	/// Guards failures_.
	std::mutex mutex_;
	/// Failure descriptions in arrival order.
	std::vector<std::string> failures_;
};
} // namespace pmon::lin::test

/// Checks `expression` from any thread: a false result is recorded in `deferred` instead of asserting. The expression
/// is evaluated exactly once, so it may have side effects.
#define PMON_DEFERRED_CHECK(deferred, expression) (deferred).Record((bool)(expression), #expression, __FILE__, __LINE__)
