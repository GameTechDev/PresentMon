// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "SessionControlWaiter.h"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <barrier>
#include <chrono>
#include <thread>
#include <vector>

namespace cap = pmon::lin::ses::cap;
namespace chro = std::chrono;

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
