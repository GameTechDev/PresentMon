// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "CallbackEventSink.h"
#include "MeasurementIpcTestHelpers.h"
#include <Measurement/StreamCoordinator.h>
#include <Measurement/StreamEvent.h>

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <thread>
#include <vector>

namespace msr = pmon::lin::msr;

// local: the core-provider coordinator discovers real recorder providers (like the other CoreCoordinatorFixture cases).
// Most meaningful in the clang-asan build: unsynchronized ingest reads binding strings that activation frees.
TEST_CASE("StreamCoordinator activation does not race present ingest on the source thread",
		  "[unit][measurement][stream_coordinator]")
{
	pmon::lin::test::CoreCoordinatorFixture fixture;
	pmon::lin::test::ObserveContext(fixture.frame, 4242);
	pmon::lin::test::WaitForRegistryResolved(*fixture.coordinator);

	std::atomic<uint64_t> events{0};
	msr::CallbackEventSink sink{[&](const msr::StreamEvent&) { events.fetch_add(1, std::memory_order_relaxed); }};
	const std::vector<msr::StreamSubscribeRequest> requests{
		{.catalogId = "#time_in_present_ms", .logicalDeviceId = std::nullopt, .pollPeriodNs = std::nullopt},
		{.catalogId = "#presented_frame_time", .logicalDeviceId = std::nullopt, .pollPeriodNs = std::nullopt},
	};
	fixture.coordinator->SubscribeToStreams(requests, sink);

	// The Frame handler is called directly from this thread, standing in for the IPC reactor.
	std::atomic<bool> stop{false};
	std::atomic<uint64_t> presents{0};
	std::thread source([&] {
		double presentStartMs = 0.0;
		while (!stop.load(std::memory_order_relaxed)) {
			pmon::lin::test::ObservePresent(fixture.frame, 4242, presentStartMs);
			presentStartMs += 16.0;
			presents.fetch_add(1, std::memory_order_relaxed);
		}
	});

	while (presents.load(std::memory_order_relaxed) == 0) {
		std::this_thread::yield();
	}
	// Every subscribe reconciles activation: all bindings are deactivated (cleared) and activated again.
	constexpr int kReconciles = 300;
	for (int i = 0; i < kReconciles; ++i) {
		fixture.coordinator->SubscribeToStreams(requests, sink);
	}
	while (presents.load(std::memory_order_relaxed) < 100) {
		std::this_thread::yield();
	}
	stop.store(true);
	source.join();

	CHECK(events.load() > 0);
	CHECK(fixture.frame.Stats().presentsIngested == presents.load());
}
