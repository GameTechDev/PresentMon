// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "MeasurementIpcTestHelpers.h"
#include <Aggregation/FrameRecord.h>
#include <Aggregation/FrameRecordCollector.h>
#include <Measurement/StreamAggregationBinding.h>
#include <Measurement/StreamCoordinator.h>

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

namespace agg = pmon::lin::agg;
namespace msr = pmon::lin::msr;
namespace test = pmon::lin::test;

// Toggles frame recording while a source thread ingests presents. Every admitted group must carry its swap
// chain, present start, and time-in-present samples; a group that started before recording turned on would
// be missing one of them.
TEST_CASE("Recording toggles never admit a partial present under concurrent ingest", "[unit][ci][frame_record]")
{
	test::CoreCoordinatorFixture fixture;
	test::ObserveContext(fixture.frame, 4242);
	test::WaitForRegistryResolved(*fixture.coordinator);

	const std::vector<std::string_view> catalogIds{"#present_start_ms", "#time_in_present_ms", "#swapchain_handle"};
	std::unordered_map<std::uint32_t, msr::StreamAggregationBinding> bindings;
	std::unordered_map<std::uint32_t, std::string> catalogById;
	std::vector<msr::StreamSubscribeRequest> requests;
	for (const std::string_view catalogId : catalogIds) {
		const std::optional<test::CatalogLeafLocation> leaf = test::FindCatalogLeaf(*fixture.coordinator, catalogId);
		REQUIRE(leaf.has_value());
		REQUIRE(leaf->entry.streamId.has_value());
		const std::optional<msr::StreamResolvedDescriptor> descriptor =
			fixture.coordinator->DescribeStream(*leaf->entry.streamId);
		REQUIRE(descriptor.has_value());
		bindings.emplace(leaf->entry.streamId->value, descriptor->aggregationBinding);
		catalogById.emplace(leaf->entry.streamId->value, std::string(catalogId));
		requests.push_back({.catalogId = catalogId, .logicalDeviceId = std::nullopt, .pollPeriodNs = std::nullopt});
	}

	agg::FrameRecordCollector collector;
	collector.SetStreamAggregationBindings(bindings);
	collector.SetStreamIdToCatalogId(catalogById);
	fixture.coordinator->SubscribeToStreams(requests, collector);

	const std::optional<test::CatalogLeafLocation> startLeaf =
		test::FindCatalogLeaf(*fixture.coordinator, "#present_start_ms");
	const std::optional<test::CatalogLeafLocation> timeLeaf =
		test::FindCatalogLeaf(*fixture.coordinator, "#time_in_present_ms");
	const std::optional<test::CatalogLeafLocation> swapLeaf =
		test::FindCatalogLeaf(*fixture.coordinator, "#swapchain_handle");
	REQUIRE(startLeaf.has_value());
	REQUIRE(timeLeaf.has_value());
	REQUIRE(swapLeaf.has_value());
	const msr::StreamId startId = *startLeaf->entry.streamId;
	const msr::StreamId timeId = *timeLeaf->entry.streamId;
	const msr::StreamId swapId = *swapLeaf->entry.streamId;

	// The Frame handler is called directly from this thread, standing in for the IPC reactor.
	std::atomic<bool> stop{false};
	std::atomic<std::uint64_t> presents{0};
	std::thread source([&] {
		double presentStartMs = 0.0;
		while (!stop.load(std::memory_order_relaxed)) {
			test::ObservePresent(fixture.frame, 4242, presentStartMs);
			presentStartMs += 16.0;
			presents.fetch_add(1, std::memory_order_relaxed);
		}
	});
	while (presents.load(std::memory_order_relaxed) == 0) {
		std::this_thread::yield();
	}

	constexpr int kToggles = 2000;
	bool enabled = false;
	for (int i = 0; i < kToggles; ++i) {
		enabled = !enabled;
		fixture.coordinator->WithPresentIngestPaused([&] { collector.SetFrameRecordingEnabled(enabled); });
		const std::uint64_t target = presents.load(std::memory_order_relaxed) + (std::uint64_t)(i % 3 + 1);
		while (presents.load(std::memory_order_relaxed) < target) {
			std::this_thread::yield();
		}
	}
	stop.store(true);
	source.join();

	const std::vector<agg::FrameRecord> records = collector.Records();
	REQUIRE(!records.empty());
	for (const agg::FrameRecord& record : records) {
		CAPTURE(record.frameIndex);
		REQUIRE(agg::FrameFieldU64(record, swapId).has_value());
		REQUIRE(agg::FrameFieldScalar(record, startId).has_value());
		REQUIRE(agg::FrameFieldScalar(record, timeId).has_value());
	}
}
