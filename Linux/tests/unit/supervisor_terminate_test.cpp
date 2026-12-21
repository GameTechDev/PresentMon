// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "SessionCaptureInternal.h"

#include <catch2/catch_test_macros.hpp>
#include <spdlog/sinks/callback_sink.h>
#include <spdlog/spdlog.h>

#include <cerrno>
#include <chrono>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

namespace cap = pmon::lin::ses::cap;

namespace {
/// Collects default-logger lines for one test and restores the previous logger.
class CapturedLog_
{
public:
	CapturedLog_()
	{
		previous_ = spdlog::default_logger();
		previousLevel_ = spdlog::get_level();
		auto sink = std::make_shared<spdlog::sinks::callback_sink_mt>([this](const spdlog::details::log_msg& msg) {
			lines_.emplace_back(msg.payload.data(), msg.payload.size());
		});
		spdlog::set_default_logger(std::make_shared<spdlog::logger>("supervisor-terminate-test", std::move(sink)));
		spdlog::set_level(spdlog::level::info);
	}

	~CapturedLog_()
	{
		spdlog::set_default_logger(previous_);
		spdlog::set_level(previousLevel_);
	}

	CapturedLog_(const CapturedLog_&) = delete;
	CapturedLog_& operator=(const CapturedLog_&) = delete;

	[[nodiscard]] bool Contains(const std::string& fragment) const
	{
		for (const std::string& line : lines_) {
			if (line.find(fragment) != std::string::npos) {
				return true;
			}
		}
		return false;
	}
private:
	std::shared_ptr<spdlog::logger> previous_;
	spdlog::level::level_enum previousLevel_ = spdlog::level::info;
	std::vector<std::string> lines_;
};

/// SIGKILLs and reaps a process that is still alive (or a zombie) when the test ends. Call Disarm() as soon as the
/// process has been reaped: the pid is then free for reuse, and a later SIGKILL could hit an unrelated process.
class ChildProcess_
{
public:
	explicit ChildProcess_(const pid_t pid)
		: pid_(pid)
	{}

	~ChildProcess_()
	{
		if (pid_ <= 0) {
			return;
		}
		(void)kill(pid_, SIGKILL);
		(void)waitpid(pid_, nullptr, 0);
	}

	ChildProcess_(const ChildProcess_&) = delete;
	ChildProcess_& operator=(const ChildProcess_&) = delete;

	/// Forgets the pid so the destructor signals nothing. Call once the process has been reaped.
	void Disarm() { pid_ = -1; }
	[[nodiscard]] pid_t Pid() const { return pid_; }
private:
	pid_t pid_ = -1;
};

[[nodiscard]] bool IsZombie_(const pid_t pid)
{
	std::ifstream stat("/proc/" + std::to_string(pid) + "/stat");
	std::string line;
	if (!std::getline(stat, line)) {
		return false;
	}
	const auto commEnd = line.rfind(')');
	if (commEnd == std::string::npos || commEnd + 2 >= line.size()) {
		return false;
	}
	return line[commEnd + 2] == 'Z';
}

[[nodiscard]] pid_t ForkExit_(const int exitCode)
{
	const pid_t child = fork();
	if (child == 0) {
		_exit(exitCode);
	}
	REQUIRE(child > 0);
	return child;
}
} // namespace

TEST_CASE("TerminateSupervisorIfRunning ignores a non-positive pid", "[unit][ci][session]")
{
	CapturedLog_ log;
	REQUIRE_FALSE(cap::TerminateSupervisorIfRunning(0).has_value());
	REQUIRE_FALSE(cap::TerminateSupervisorIfRunning(-1).has_value());
	REQUIRE_FALSE(log.Contains("stopping supervisor"));
	REQUIRE_FALSE(log.Contains("SIGTERM supervisor"));
}

TEST_CASE("TerminateSupervisorIfRunning does not signal an already reaped child", "[unit][ci][session]")
{
	const pid_t child = ForkExit_(0);
	ChildProcess_ guard(child);
	int status = 0;
	REQUIRE(waitpid(child, &status, 0) == child);
	guard.Disarm();

	CapturedLog_ log;
	REQUIRE_FALSE(cap::TerminateSupervisorIfRunning(child).has_value());
	REQUIRE_FALSE(log.Contains("stopping supervisor"));
	REQUIRE_FALSE(log.Contains("SIGTERM supervisor"));
}

TEST_CASE("TerminateSupervisorIfRunning reaps a zombie without signaling", "[unit][ci][session]")
{
	const pid_t child = ForkExit_(9);
	ChildProcess_ guard(child);
	bool zombie = false;
	for (int attempt = 0; attempt < 50; ++attempt) {
		if (IsZombie_(child)) {
			zombie = true;
			break;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}
	REQUIRE(zombie);

	CapturedLog_ log;
	const std::optional<int> exitCode = cap::TerminateSupervisorIfRunning(child);
	if (exitCode) {
		guard.Disarm();
	}
	REQUIRE(exitCode == 9);
	REQUIRE_FALSE(log.Contains("stopping supervisor"));
	REQUIRE_FALSE(log.Contains("SIGTERM supervisor"));
	REQUIRE(waitpid(child, nullptr, WNOHANG) == -1);
	REQUIRE(errno == ECHILD);
}

TEST_CASE("TerminateSupervisorIfRunning does not signal a pid it never owned", "[unit][ci][session]")
{
	int pipefd[2] = {-1, -1};
	REQUIRE(pipe(pipefd) == 0);
	const pid_t child = fork();
	if (child == 0) {
		const pid_t grandchild = fork();
		if (grandchild == 0) {
			(void)close(pipefd[0]);
			(void)close(pipefd[1]);
			(void)sleep(30);
			_exit(0);
		}
		(void)close(pipefd[0]);
		const ssize_t wrote = write(pipefd[1], &grandchild, sizeof grandchild);
		(void)close(pipefd[1]);
		_exit(wrote == (ssize_t)sizeof grandchild ? 0 : 1);
	}
	REQUIRE(child > 0);
	(void)close(pipefd[1]);
	pid_t grandchild = -1;
	const ssize_t got = read(pipefd[0], &grandchild, sizeof grandchild);
	(void)close(pipefd[0]);
	int status = 0;
	REQUIRE(waitpid(child, &status, 0) == child);
	REQUIRE(got == (ssize_t)sizeof grandchild);
	REQUIRE(grandchild > 0);
	// Not our child, and still alive (asleep) for the whole test, so its pid cannot have been reused: the guard may
	// safely SIGKILL it at the end. It stays armed because this test never reaps it.
	ChildProcess_ guard(grandchild);

	CapturedLog_ log;
	REQUIRE_FALSE(cap::TerminateSupervisorIfRunning(grandchild).has_value());
	REQUIRE(kill(grandchild, 0) == 0);
	REQUIRE_FALSE(log.Contains("stopping supervisor"));
	REQUIRE_FALSE(log.Contains("SIGTERM supervisor"));
}

TEST_CASE("TerminateSupervisorIfRunning stops a live child", "[unit][ci][session]")
{
	// The close-on-exec pipe reads EOF once the child has exec'd; a SIGTERM before that would land in this test
	// binary's own copy and its signal handler.
	int execed[2] = {-1, -1};
	REQUIRE(pipe2(execed, O_CLOEXEC) == 0);
	const pid_t child = fork();
	if (child == 0) {
		execl("/bin/sleep", "sleep", "30", static_cast<char*>(nullptr));
		_exit(127);
	}
	REQUIRE(child > 0);
	ChildProcess_ guard(child);
	(void)close(execed[1]);
	char byte = 0;
	REQUIRE(read(execed[0], &byte, 1) == 0);
	(void)close(execed[0]);

	CapturedLog_ log;
	const auto started = std::chrono::steady_clock::now();
	const std::optional<int> exitCode = cap::TerminateSupervisorIfRunning(child);
	const auto elapsed = std::chrono::steady_clock::now() - started;
	if (exitCode) {
		guard.Disarm();
	}

	REQUIRE(elapsed < std::chrono::seconds(2));
	REQUIRE(exitCode == 128 + SIGTERM);
	REQUIRE(log.Contains("stopping supervisor"));
	REQUIRE_FALSE(log.Contains("SIGTERM supervisor"));
	REQUIRE(kill(child, 0) != 0);
	REQUIRE(errno == ESRCH);
	REQUIRE(waitpid(child, nullptr, WNOHANG) == -1);
	REQUIRE(errno == ECHILD);
}
