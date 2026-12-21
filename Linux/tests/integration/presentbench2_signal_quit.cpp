// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "CaptureTestUtil.h"

#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <csignal>
#include <cstdint>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <sys/wait.h>
#include <system_error>
#include <thread>
#include <unistd.h>
#include <vector>

#ifndef PMON_PRESENTBENCH2_EXE
#define PMON_PRESENTBENCH2_EXE "presentbench2"
#endif

namespace {
using pmon::lin::test::HasGraphicalSession;
using pmon::lin::test::ParseUint64Field;
using pmon::lin::test::WaitForLogLine;

/// Longest time for Vulkan setup to reach the frame loop (a slow driver start can take many seconds).
constexpr std::chrono::seconds kReadyTimeout{30};
/// Time the frame loop runs after it began, so the run has presented frames before the signal.
constexpr std::chrono::milliseconds kFramesAfterReady{500};
/// Longest acceptable time from the signal to the process exiting.
constexpr std::chrono::seconds kExitTimeout{10};

/// Waits up to `timeout` for `pid` to exit and returns its raw wait status, or nullopt while it still runs.
[[nodiscard]] std::optional<int> WaitForExit(const pid_t pid, const std::chrono::milliseconds timeout)
{
	const auto deadline = std::chrono::steady_clock::now() + timeout;
	while (true) {
		int status = 0;
		if (waitpid(pid, &status, WNOHANG) == pid) {
			return status;
		}
		if (std::chrono::steady_clock::now() >= deadline) {
			return std::nullopt;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}
}

/// Kills and reaps a presentbench2 child that a failed check left running.
class ChildGuard_
{
public:
	/// Takes ownership of the child `pid`.
	explicit ChildGuard_(const pid_t pid)
		: pid_(pid)
	{}

	/// Kills and reaps the child unless Release was called.
	~ChildGuard_()
	{
		if (pid_ > 0) {
			(void)kill(pid_, SIGKILL);
			(void)waitpid(pid_, nullptr, 0);
		}
	}

	/// Stops ownership once the child has been reaped.
	void Release() { pid_ = -1; }

	ChildGuard_(const ChildGuard_&) = delete;
	ChildGuard_& operator=(const ChildGuard_&) = delete;
private:
	/// Child process id, or -1 once released.
	pid_t pid_ = -1;
};

/// Outcome of one presentbench2 run that was stopped by a signal.
struct SignalRun_
{
	/// Exit code when the process exited normally, or -1 for any other end.
	int exitCode = -1;
	/// True when the process was still running when the signal was sent.
	bool runningAtSignal = false;
	/// Contents of the presentbench2 log file after the process ended.
	std::string log;
};

/// Starts presentbench2 with unlimited frames, sends `signal` after the warm-up, and reports how it ended.
[[nodiscard]] SignalRun_ RunUntilSignal(const int signal, const std::string& label)
{
	const auto logPath = std::filesystem::current_path() /
						 ("presentbench2-" + label + "-" + std::to_string((uint32_t)getpid()) + ".log");
	std::error_code ec;
	std::filesystem::remove(logPath, ec);

	// Argument storage is built before fork so the child only calls async-signal-safe functions.
	std::vector<std::string> args{PMON_PRESENTBENCH2_EXE, "--wsi", "auto", "--frame-sleep", "10", "--log",
								  logPath.string()};
	std::vector<char*> argv;
	argv.reserve(args.size() + 1);
	for (std::string& arg : args) {
		argv.push_back(arg.data());
	}
	argv.push_back(nullptr);

	const pid_t pid = fork();
	if (pid == 0) {
		const int devNull = open("/dev/null", O_WRONLY);
		if (devNull >= 0) {
			(void)dup2(devNull, STDOUT_FILENO);
			(void)dup2(devNull, STDERR_FILENO);
		}
		execv(argv[0], argv.data());
		_exit(127);
	}
	SignalRun_ run;
	if (pid < 0) {
		return run;
	}
	ChildGuard_ guard(pid);

	// Readiness is the log line written when the frame loop begins; a child that dies during setup is reported by
	// the exit check below, with its log attached.
	(void)WaitForLogLine(logPath, "beginning frame loop",
						 std::chrono::duration_cast<std::chrono::milliseconds>(kReadyTimeout));
	std::this_thread::sleep_for(kFramesAfterReady);
	std::optional<int> status = WaitForExit(pid, std::chrono::milliseconds(0));
	run.runningAtSignal = !status.has_value();
	if (run.runningAtSignal) {
		(void)kill(pid, signal);
		status = WaitForExit(pid, std::chrono::duration_cast<std::chrono::milliseconds>(kExitTimeout));
	}
	if (status.has_value()) {
		guard.Release();
		if (WIFEXITED(*status)) {
			run.exitCode = WEXITSTATUS(*status);
		}
	}

	std::ifstream logFile(logPath);
	std::ostringstream text;
	text << logFile.rdbuf();
	run.log = text.str();
	return run;
}
} // namespace

TEST_CASE("presentbench2 ends its frame loop and exits 0 on SIGTERM", "[integration][presentbench2][signal]")
{
	REQUIRE(HasGraphicalSession());
	const SignalRun_ run = RunUntilSignal(SIGTERM, "sigterm");
	INFO(run.log);
	REQUIRE(run.runningAtSignal);
	REQUIRE(run.exitCode == 0);
	REQUIRE(run.log.find("Frame loop completed") != std::string::npos);
	const auto frames = ParseUint64Field(run.log, "app_frames=");
	REQUIRE(frames.has_value());
	REQUIRE(*frames > 0);
}

TEST_CASE("presentbench2 ends its frame loop and exits 0 on SIGINT", "[integration][presentbench2][signal]")
{
	REQUIRE(HasGraphicalSession());
	const SignalRun_ run = RunUntilSignal(SIGINT, "sigint");
	INFO(run.log);
	REQUIRE(run.runningAtSignal);
	REQUIRE(run.exitCode == 0);
	REQUIRE(run.log.find("Frame loop completed") != std::string::npos);
}
