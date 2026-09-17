// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "SessionControlWaiter.h"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <thread>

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
