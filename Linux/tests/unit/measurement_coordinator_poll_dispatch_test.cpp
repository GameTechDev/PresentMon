// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "CallbackEventSink.h"
#include "Measurement/StreamEvent.h"
#include "MeasurementIpcTestHelpers.h"
#include <Measurement/StreamCoordinator.h>
#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <sys/types.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace msr = pmon::lin::msr;

TEST_CASE("StreamCoordinator dispatches Poll via PollScheduler subscriptions", "[unit][measurement]")
{
	// The sink and its state are declared before the fixture: the fixture owns the poll thread and is destroyed first,
	// so no poll can reach the sink after it is gone.
	std::atomic<std::size_t> sampleCount{0};
	// Set before subscribing; the poll thread reads it only after SubscribeToStreams.
	std::optional<msr::StreamId> cpuId;
	msr::CallbackEventSink sink{[&](const msr::StreamEvent event) {
		if (cpuId.has_value() && event.streamId == *cpuId) {
			sampleCount.fetch_add(1);
		}
	}};
	pmon::lin::test::CoreCoordinatorFixture fixture;
	pmon::lin::test::ObserveContext(fixture.frame, 4242);
	pmon::lin::test::WaitForRegistryResolved(*fixture.coordinator);
	const auto cpuRow = pmon::lin::test::FindCatalogLeaf(*fixture.coordinator, "#cpu_util_percent");
	REQUIRE(cpuRow.has_value());
	REQUIRE_FALSE(cpuRow->logicalDeviceId.has_value());

	REQUIRE(cpuRow->entry.streamId.has_value());
	cpuId = *cpuRow->entry.streamId;
	const std::vector<msr::StreamSubscribeRequest> subscribeRequests{
		{.catalogId = cpuRow->entry.catalogId, .logicalDeviceId = std::nullopt, .pollPeriodNs = 10'000'000ULL}};
	fixture.coordinator->SubscribeToStreams(subscribeRequests, sink);
	std::this_thread::sleep_for(std::chrono::milliseconds(150));
	REQUIRE(sampleCount.load() > 0);
}
