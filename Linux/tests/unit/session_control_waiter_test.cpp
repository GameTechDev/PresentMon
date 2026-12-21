// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "SessionControlWaiter.h"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <barrier>
#include <cerrno>
#include <chrono>
#include <optional>
#include <thread>
#include <vector>

#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

namespace cap = pmon::lin::ses::cap;
namespace chro = std::chrono;

namespace {
/// Sets SIGCHLD to SIG_IGN (the kernel then reaps children itself) and restores the previous action on exit.
class ScopedSigchldIgnore_
{
public:
	ScopedSigchldIgnore_()
	{
		struct sigaction ignore{};
		ignore.sa_handler = SIG_IGN;
		sigemptyset(&ignore.sa_mask);
		REQUIRE(sigaction(SIGCHLD, &ignore, &previous_) == 0);
	}
	~ScopedSigchldIgnore_() { (void)sigaction(SIGCHLD, &previous_, nullptr); }
	ScopedSigchldIgnore_(const ScopedSigchldIgnore_&) = delete;
	ScopedSigchldIgnore_& operator=(const ScopedSigchldIgnore_&) = delete;
private:
	struct sigaction previous_{};
};
} // namespace

TEST_CASE("SessionControlWaiter reports supervisor exit when the kernel auto-reaped it", "[unit][ci][session]")
{
	// With SIGCHLD ignored the supervisor is reaped by the kernel, so waitpid reports ECHILD once it exits. That must
	// end the wait (with no exit status) rather than leave WaitForEvent returning None forever.
	const ScopedSigchldIgnore_ ignoreSigchld;
	const pid_t child = fork();
	if (child == 0) {
		_exit(0);
	}
	REQUIRE(child > 0);

	cap::SessionControlWaiter wait;
	wait.SetSupervisorPid(child);
	bool sawExit = false;
	for (int attempt = 0; attempt < 100; ++attempt) {
		if (wait.WaitForEvent(chro::milliseconds(10)) == cap::CaptureControlEvent::SupervisorExit) {
			sawExit = true;
			break;
		}
	}
	REQUIRE(sawExit);
	CHECK_FALSE(wait.SupervisorExitCode().has_value());
	// The exit stays latched.
	REQUIRE(wait.PollSupervisorExit() == cap::CaptureControlEvent::SupervisorExit);
	REQUIRE(wait.WaitForEvent(chro::milliseconds(0)) == cap::CaptureControlEvent::SupervisorExit);
}

TEST_CASE("SessionControlWaiter delivers SegmentBoundary", "[unit][ci][session]")
{
	cap::SessionControlWaiter wait;
	std::thread signalThread([&wait] {
		std::this_thread::sleep_for(chro::milliseconds(10));
		wait.RequestSegmentBoundary();
	});
	const cap::CaptureControlEvent event = wait.WaitForEvent(chro::milliseconds(500));
	signalThread.join();
	REQUIRE(event == cap::CaptureControlEvent::SegmentBoundary);
}

TEST_CASE("SessionControlWaiter prioritizes terminate over segment boundary", "[unit][ci][session]")
{
	cap::SessionControlWaiter wait;
	wait.RequestSegmentBoundary();
	wait.RequestTerminateWorkload();
	const cap::CaptureControlEvent first = wait.WaitForEvent(chro::milliseconds(0));
	REQUIRE(first == cap::CaptureControlEvent::TerminateWorkload);
	const cap::CaptureControlEvent second = wait.WaitForEvent(chro::milliseconds(0));
	REQUIRE(second == cap::CaptureControlEvent::SegmentBoundary);
}

TEST_CASE("SessionControlWaiter supervisor poll preserves immediate segment boundary", "[unit][ci][session]")
{
	cap::SessionControlWaiter wait;
	wait.RequestSegmentBoundary();

	REQUIRE(wait.PollSupervisorExit() == cap::CaptureControlEvent::None);
	REQUIRE(wait.WaitForEvent(chro::milliseconds(0)) == cap::CaptureControlEvent::SegmentBoundary);
}

TEST_CASE("SessionControlWaiter ResetEpisodeFlags clears episode bits not shutdown", "[unit][ci][session]")
{
	cap::SessionControlWaiter wait;
	wait.RequestShutdown();
	wait.RequestSegmentBoundary();
	wait.ResetEpisodeFlags();
	REQUIRE(wait.IsShutdownPending());
	const cap::CaptureControlEvent event = wait.WaitForEvent(chro::milliseconds(0));
	REQUIRE(event == cap::CaptureControlEvent::Shutdown);
}

TEST_CASE("SessionControlWaiter concurrent episode requests serialize with WaitForEvent",
		  "[unit][ci][session_control_waiter]")
{
	cap::SessionControlWaiter wait;
	std::atomic<int> segmentRequests{0};
	std::atomic<int> terminateRequests{0};

	constexpr int kThreads = 6;
	std::barrier start{kThreads + 1};
	std::vector<std::thread> threads;
	for (int t = 0; t < kThreads; ++t) {
		threads.emplace_back([&, t] {
			start.arrive_and_wait();
			for (int i = 0; i < 40; ++i) {
				if ((t + i) % 2 == 0) {
					wait.RequestSegmentBoundary();
					segmentRequests.fetch_add(1, std::memory_order_relaxed);
				} else {
					wait.RequestTerminateWorkload();
					terminateRequests.fetch_add(1, std::memory_order_relaxed);
				}
			}
		});
	}
	start.arrive_and_wait();
	for (std::thread& thread : threads) {
		thread.join();
	}

	int segmentDrained = 0;
	int terminateDrained = 0;
	for (int i = 0; i < segmentRequests.load() + terminateRequests.load() + 8; ++i) {
		const cap::CaptureControlEvent event = wait.WaitForEvent(chro::milliseconds(0));
		if (event == cap::CaptureControlEvent::None) {
			break;
		}
		if (event == cap::CaptureControlEvent::SegmentBoundary) {
			++segmentDrained;
		}
		if (event == cap::CaptureControlEvent::TerminateWorkload) {
			++terminateDrained;
		}
	}
	REQUIRE(segmentDrained >= 1);
	REQUIRE(terminateDrained >= 1);
}

TEST_CASE("SessionControlWaiter shutdown wins concurrent episode requests", "[unit][ci][session_control_waiter]")
{
	cap::SessionControlWaiter wait;
	std::atomic<bool> stop{false};

	std::thread shutdownPoster([&] {
		std::this_thread::sleep_for(chro::milliseconds(2));
		wait.RequestShutdown();
		stop.store(true);
	});

	std::vector<std::thread> episodePosters;
	for (int t = 0; t < 4; ++t) {
		episodePosters.emplace_back([&] {
			while (!stop.load(std::memory_order_relaxed)) {
				wait.RequestSegmentBoundary();
			}
		});
	}
	shutdownPoster.join();
	for (std::thread& thread : episodePosters) {
		thread.join();
	}

	const cap::CaptureControlEvent first = wait.WaitForEvent(chro::milliseconds(100));
	REQUIRE(first == cap::CaptureControlEvent::Shutdown);
}

TEST_CASE("SessionControlWaiter reaps a supervisor and keeps its exit code", "[unit][ci][session]")
{
	const pid_t child = fork();
	if (child == 0) {
		_exit(4);
	}
	REQUIRE(child > 0);

	cap::SessionControlWaiter wait;
	wait.SetSupervisorPid(child);
	std::optional<int> exitCode;
	bool sawExit = false;
	for (int attempt = 0; attempt < 50; ++attempt) {
		if (wait.PollSupervisorExit() == cap::CaptureControlEvent::SupervisorExit) {
			sawExit = true;
			exitCode = wait.SupervisorExitCode();
			break;
		}
		std::this_thread::sleep_for(chro::milliseconds(10));
	}
	REQUIRE(sawExit);
	REQUIRE(exitCode.has_value());
	REQUIRE(*exitCode == 4);
	// The exit stays latched so later polls still report SupervisorExit without waiting again.
	REQUIRE(wait.PollSupervisorExit() == cap::CaptureControlEvent::SupervisorExit);
	const std::optional<int> latched = wait.SupervisorExitCode();
	REQUIRE(latched.has_value());
	REQUIRE(*latched == 4);

	int status = 0;
	REQUIRE(waitpid(child, &status, WNOHANG) == -1);
	REQUIRE(errno == ECHILD);
}
