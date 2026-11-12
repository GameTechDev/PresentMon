// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Aggregation/FrameRecordCollector.h>
#include <Aggregation/FrameRecord.h>
#include <Measurement/StreamAggregationBinding.h>
#include <Measurement/StreamEvent.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <barrier>
#include <cstdint>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace msr = pmon::lin::msr;
namespace agg = pmon::lin::agg;

namespace {
msr::StreamEvent MakePresentMeasurement(const msr::StreamId streamId, const msr::GroupId groupId, const double ms,
										const msr::TimestampNs timestampNs = msr::TimestampNs{})
{
	return msr::StreamEvent{.groupId = groupId, .streamId = streamId, .timestampNs = timestampNs, .value = ms};
}

msr::StreamEvent MakeSwapchainHandle(const msr::StreamId streamId, const msr::GroupId groupId,
									 const std::uint64_t handle,
									 const msr::TimestampNs timestampNs = msr::TimestampNs{})
{
	return msr::StreamEvent{.groupId = groupId,
							.streamId = streamId,
							.timestampNs = timestampNs,
							.value = msr::StreamPayload{std::in_place_type<std::uint64_t>, handle}};
}

msr::StreamEvent MakeSegmentSample(const msr::StreamId streamId, const double value, const msr::TimestampNs timestampNs)
{
	return msr::StreamEvent{.streamId = streamId, .timestampNs = timestampNs, .value = value};
}

msr::StreamEvent MakeConcurrentSegmentSample(const msr::StreamId streamId, const double value,
											 const msr::TimestampNs timestampNs)
{
	return msr::StreamEvent{.streamId = streamId, .timestampNs = timestampNs, .value = value};
}

void EmitPresentWithoutEndTriplet_(agg::FrameRecordCollector& collector, const msr::GroupId group,
								   const msr::TimestampNs timestampNs, const double startMs,
								   const double timeInPresentMs, const std::uint64_t swapchainHandle)
{
	collector.OnEvent(MakePresentMeasurement(msr::StreamId{1}, group, startMs, timestampNs));
	collector.OnEvent(MakePresentMeasurement(msr::StreamId{3}, group, timeInPresentMs, timestampNs));
	collector.OnEvent(MakeSwapchainHandle(msr::StreamId{4}, group, swapchainHandle, timestampNs));
}

void BindPresentTriplet_(agg::FrameRecordCollector& collector)
{
	collector.SetStreamAggregationBindings({
		{1, msr::aggb::kFrameEssentialAnchor},
		{2, msr::aggb::kFrameEssential},
		{3, msr::aggb::kFrameEssentialSegmentSample},
		{4, msr::aggb::kFrameEssential},
	});
}

void BindPresentWithoutEnd_(agg::FrameRecordCollector& collector)
{
	collector.SetStreamAggregationBindings({
		{1, msr::aggb::kFrameEssentialAnchor},
		{3, msr::aggb::kFrameEssentialSegmentSample},
		{4, msr::aggb::kFrameEssential},
	});
}

void BindSegmentTelemetry_(agg::FrameRecordCollector& collector, const std::uint32_t streamId)
{
	std::unordered_map<std::uint32_t, msr::StreamAggregationBinding> bindings;
	bindings.emplace(streamId, msr::aggb::kSegmentDefault);
	collector.SetStreamAggregationBindings(std::move(bindings));
}

void SetCollectorIdMap(agg::FrameRecordCollector& collector, std::unordered_map<std::uint32_t, std::string> idMap)
{
	collector.SetStreamIdToCatalogId(std::move(idMap));
}
} // namespace

TEST_CASE("FrameRecordCollector correlates present start and time-in-present without end stream",
		  "[unit][ci][frame_record]")
{
	std::unordered_map<std::uint32_t, std::string> idMap{
		{1, "#present_start_ms"},
		{3, "#time_in_present_ms"},
		{4, "#swapchain_handle"},
	};
	agg::FrameRecordCollector collector;
	SetCollectorIdMap(collector, std::move(idMap));
	BindPresentWithoutEnd_(collector);
	collector.SetFrameRecordingEnabled(true);
	const msr::GroupId group{1};
	collector.OnEvent(MakePresentMeasurement(msr::StreamId{1}, group, 0.9));
	collector.OnEvent(MakePresentMeasurement(msr::StreamId{3}, group, 0.1));
	collector.OnEvent(MakeSwapchainHandle(msr::StreamId{4}, group, 0xABCULL));

	REQUIRE(collector.Records().size() == 1);
	const std::vector<agg::FrameRecord> records = collector.Records();
	const agg::FrameRecord& record = records[0];
	REQUIRE(agg::PresentStartMsForStream(record, msr::StreamId{1}) == Catch::Approx(0.9));
	REQUIRE(agg::PresentEndMsForStreams(record, msr::StreamId{2}, msr::StreamId{1}, msr::StreamId{3}) ==
			Catch::Approx(1.0));
	REQUIRE(agg::FrameFieldScalar(record, msr::StreamId{3}) == Catch::Approx(0.1));
}

TEST_CASE("FrameRecordCollector correlates present measurement triplets", "[unit][ci][frame_record]")
{
	std::unordered_map<std::uint32_t, std::string> idMap{
		{1, "#present_start_ms"},
		{2, "#present_end_ms"},
		{3, "#time_in_present_ms"},
		{4, "#swapchain_handle"},
	};
	agg::FrameRecordCollector collector;
	SetCollectorIdMap(collector, std::move(idMap));
	BindPresentTriplet_(collector);
	collector.SetFrameRecordingEnabled(true);
	const msr::GroupId group{1};
	collector.OnEvent(MakePresentMeasurement(msr::StreamId{1}, group, 0.9));
	collector.OnEvent(MakePresentMeasurement(msr::StreamId{3}, group, 0.1));
	collector.OnEvent(MakeSwapchainHandle(msr::StreamId{4}, group, 0xABCULL));
	collector.OnEvent(MakePresentMeasurement(msr::StreamId{2}, group, 1.0));

	REQUIRE(collector.Records().size() == 1);
	const std::vector<agg::FrameRecord> records = collector.Records();
	const agg::FrameRecord& record = records[0];
	REQUIRE(agg::FrameFieldU64(record, msr::StreamId{4}) == 0xABCULL);
	REQUIRE(agg::PresentStartMsForStream(record, msr::StreamId{1}) == Catch::Approx(0.9));
	REQUIRE(agg::FrameFieldScalar(record, msr::StreamId{2}) == Catch::Approx(1.0));
	REQUIRE(agg::FrameFieldScalar(record, msr::StreamId{3}) == Catch::Approx(0.1));
}

TEST_CASE("FrameRecordCollector finalizes when swapchain arrives before present end", "[unit][ci][frame_record]")
{
	std::unordered_map<std::uint32_t, std::string> idMap{
		{1, "#present_start_ms"},
		{2, "#present_end_ms"},
		{4, "#swapchain_handle"},
	};
	agg::FrameRecordCollector collector;
	SetCollectorIdMap(collector, std::move(idMap));
	collector.SetStreamAggregationBindings({
		{1, msr::aggb::kFrameEssentialAnchor},
		{2, msr::aggb::kFrameEssential},
		{4, msr::aggb::kFrameEssential},
	});
	collector.SetFrameRecordingEnabled(true);
	const msr::GroupId group{1};
	collector.OnEvent(MakePresentMeasurement(msr::StreamId{1}, group, 0.9));
	collector.OnEvent(MakeSwapchainHandle(msr::StreamId{4}, group, 0xDEFULL));
	collector.OnEvent(MakePresentMeasurement(msr::StreamId{2}, group, 1.0));

	REQUIRE(collector.Records().size() == 1);
	REQUIRE(agg::FrameFieldU64(collector.Records()[0], msr::StreamId{4}) == 0xDEFULL);
}

TEST_CASE("FrameRecordCollector pairs interleaved frames by group id", "[unit][ci][frame_record]")
{
	std::unordered_map<std::uint32_t, std::string> idMap{
		{1, "#present_start_ms"},
		{3, "#time_in_present_ms"},
	};
	agg::FrameRecordCollector collector;
	SetCollectorIdMap(collector, std::move(idMap));
	collector.SetStreamAggregationBindings({
		{1, msr::aggb::kFrameEssentialAnchor},
		{3, msr::aggb::kFrameEssentialSegmentSample},
	});
	collector.SetFrameRecordingEnabled(true);
	collector.OnEvent(MakePresentMeasurement(msr::StreamId{1}, msr::GroupId{1}, 1.0));
	collector.OnEvent(MakePresentMeasurement(msr::StreamId{1}, msr::GroupId{2}, 2.0));
	collector.OnEvent(MakePresentMeasurement(msr::StreamId{3}, msr::GroupId{1}, 0.5));
	collector.OnEvent(MakePresentMeasurement(msr::StreamId{3}, msr::GroupId{2}, 0.5));

	REQUIRE(collector.Records().size() == 2);
	REQUIRE(agg::PresentStartMsForStream(collector.Records()[0], msr::StreamId{1}) == Catch::Approx(1.0));
	REQUIRE(agg::PresentEndMsForStreams(collector.Records()[0], msr::StreamId{2}, msr::StreamId{1}, msr::StreamId{3}) ==
			Catch::Approx(1.5));
	REQUIRE(agg::PresentStartMsForStream(collector.Records()[1], msr::StreamId{1}) == Catch::Approx(2.0));
	REQUIRE(agg::PresentEndMsForStreams(collector.Records()[1], msr::StreamId{2}, msr::StreamId{1}, msr::StreamId{3}) ==
			Catch::Approx(2.5));
}

TEST_CASE("FrameRecordCollector does not hold optional frame intervals across groups", "[unit][ci][frame_record]")
{
	agg::FrameRecordCollector collector;
	collector.SetStreamIdToCatalogId({
		{1, "#present_start_ms"},
		{3, "#time_in_present_ms"},
		{4, "#swapchain_handle"},
		{5, "#presented_frame_time"},
	});
	collector.SetStreamAggregationBindings({
		{1, msr::aggb::kFrameEssentialAnchor},
		{3, msr::aggb::kFrameEssentialSegmentSample},
		{4, msr::aggb::kFrameEssential},
		{5, msr::aggb::kFrameOptionalSegmentSample},
	});
	collector.SetFrameRecordingEnabled(true);

	collector.OnEvent(MakePresentMeasurement(msr::StreamId{5}, msr::GroupId{1}, 16.0));
	EmitPresentWithoutEndTriplet_(collector, msr::GroupId{1}, msr::TimestampNs{}, 16.0, 1.0, 0x1000);
	EmitPresentWithoutEndTriplet_(collector, msr::GroupId{2}, msr::TimestampNs{}, 20.0, 1.0, 0x2000);

	const std::vector<agg::FrameRecord> records = collector.Records();
	REQUIRE(records.size() == 2);
	REQUIRE(agg::FrameFieldScalar(records[0], msr::StreamId{5}) == Catch::Approx(16.0));
	REQUIRE_FALSE(agg::FrameFieldScalar(records[1], msr::StreamId{5}).has_value());
	REQUIRE_FALSE(records[1].associatedMetrics.contains(msr::StreamId{5}));
}

TEST_CASE("FrameRecordCollector merges frame fields within one group", "[unit][ci][frame_record]")
{
	std::unordered_map<std::uint32_t, std::string> idMap{
		{1, "#present_start_ms"},
		{2, "#present_end_ms"},
		{3, "#time_in_present_ms"},
		{4, "#swapchain_handle"},
	};
	agg::FrameRecordCollector collector;
	SetCollectorIdMap(collector, std::move(idMap));
	BindPresentTriplet_(collector);
	collector.SetFrameRecordingEnabled(true);
	const msr::GroupId group{5};
	collector.OnEvent(MakePresentMeasurement(msr::StreamId{1}, group, 0.9));
	collector.OnEvent(MakePresentMeasurement(msr::StreamId{3}, group, 0.1));
	collector.OnEvent(MakeSwapchainHandle(msr::StreamId{4}, group, 0xABCULL));
	collector.OnEvent(MakePresentMeasurement(msr::StreamId{2}, group, 1.0));

	REQUIRE(collector.Records().size() == 1);
	const std::vector<agg::FrameRecord> records = collector.Records();
	const agg::FrameRecord& record = records[0];
	REQUIRE(agg::PresentStartMsForStream(record, msr::StreamId{1}) == Catch::Approx(0.9));
	REQUIRE(agg::FrameFieldScalar(record, msr::StreamId{2}) == Catch::Approx(1.0));
	REQUIRE(agg::FrameFieldScalar(record, msr::StreamId{3}) == Catch::Approx(0.1));
	REQUIRE(agg::FrameFieldU64(record, msr::StreamId{4}) == 0xABCULL);
}

TEST_CASE("FrameRecordCollector accrues telemetry while frame recording disabled", "[unit][ci][frame_record]")
{
	std::unordered_map<std::uint32_t, std::string> idMap{
		{1, "#present_start_ms"},
		{2, "#present_end_ms"},
		{10, "#cpu_util_percent"},
	};
	agg::FrameRecordCollector collector;
	SetCollectorIdMap(collector, std::move(idMap));
	collector.SetStreamAggregationBindings({
		{1, msr::aggb::kFrameEssentialAnchor},
		{2, msr::aggb::kFrameEssential},
		{10, msr::aggb::kSegmentDefault},
	});
	collector.OnEvent(MakePresentMeasurement(msr::StreamId{10}, msr::GroupId{}, 42.0));
	REQUIRE(collector.Records().empty());

	collector.SetFrameRecordingEnabled(true);
	const msr::GroupId group{1};
	collector.OnEvent(MakePresentMeasurement(msr::StreamId{1}, group, 0.0));
	collector.OnEvent(MakePresentMeasurement(msr::StreamId{2}, group, 1.0));

	REQUIRE(collector.Records().size() == 1);
	REQUIRE(msr::StreamPayloadAsDouble(collector.Records()[0].associatedMetrics.at(msr::StreamId{10})) ==
			Catch::Approx(42.0));
}

TEST_CASE("FrameRecordCollector keeps hold-last metrics distinct per stream id", "[unit][ci][frame_record]")
{
	std::unordered_map<std::uint32_t, std::string> idMap{
		{1, "#present_start_ms"},
		{2, "#present_end_ms"},
		{10, "#gpu_util_percent"},
		{11, "#gpu_util_percent"},
	};
	agg::FrameRecordCollector collector;
	SetCollectorIdMap(collector, std::move(idMap));
	collector.SetStreamAggregationBindings({
		{1, msr::aggb::kFrameEssentialAnchor},
		{2, msr::aggb::kFrameEssential},
		{10, msr::aggb::kSegmentDefault},
		{11, msr::aggb::kSegmentDefault},
	});
	collector.OnEvent(MakePresentMeasurement(msr::StreamId{10}, msr::GroupId{}, 30.0));
	collector.OnEvent(MakePresentMeasurement(msr::StreamId{11}, msr::GroupId{}, 70.0));
	collector.SetFrameRecordingEnabled(true);
	const msr::GroupId group{1};
	collector.OnEvent(MakePresentMeasurement(msr::StreamId{1}, group, 0.0));
	collector.OnEvent(MakePresentMeasurement(msr::StreamId{2}, group, 1.0));

	REQUIRE(collector.Records().size() == 1);
	REQUIRE(msr::StreamPayloadAsDouble(collector.Records()[0].associatedMetrics.at(msr::StreamId{10})) ==
			Catch::Approx(30.0));
	REQUIRE(msr::StreamPayloadAsDouble(collector.Records()[0].associatedMetrics.at(msr::StreamId{11})) ==
			Catch::Approx(70.0));
}

TEST_CASE("FrameRecordCollector blocks younger complete frame until head completes", "[unit][ci][frame_record]")
{
	std::unordered_map<std::uint32_t, std::string> idMap{
		{1, "#present_start_ms"},
		{3, "#time_in_present_ms"},
		{4, "#swapchain_handle"},
	};
	agg::FrameRecordCollector collector;
	SetCollectorIdMap(collector, std::move(idMap));
	BindPresentWithoutEnd_(collector);
	collector.SetFrameRecordingEnabled(true);
	const msr::TimestampNs t0{0};
	collector.OnEvent(MakePresentMeasurement(msr::StreamId{1}, msr::GroupId{1}, 1.0, t0));
	EmitPresentWithoutEndTriplet_(collector, msr::GroupId{2}, t0, 2.0, 0.5, 0xBEEFULL);

	REQUIRE(collector.Records().empty());
	EmitPresentWithoutEndTriplet_(collector, msr::GroupId{1}, t0, 1.0, 0.5, 0xDEADULL);

	REQUIRE(collector.Records().size() == 2);
	REQUIRE(agg::PresentStartMsForStream(collector.Records()[0], msr::StreamId{1}) == Catch::Approx(1.0));
	REQUIRE(agg::PresentStartMsForStream(collector.Records()[1], msr::StreamId{1}) == Catch::Approx(2.0));
}

TEST_CASE("FrameRecordCollector times out incomplete head and releases partial fields", "[unit][ci][frame_record]")
{
	std::unordered_map<std::uint32_t, std::string> idMap{
		{1, "#present_start_ms"},
		{3, "#time_in_present_ms"},
		{4, "#swapchain_handle"},
		{10, "#cpu_util_percent"},
	};
	agg::FrameRecordCollector collector;
	SetCollectorIdMap(collector, std::move(idMap));
	collector.SetStreamAggregationBindings({
		{1, msr::aggb::kFrameEssentialAnchor},
		{3, msr::aggb::kFrameEssentialSegmentSample},
		{4, msr::aggb::kFrameEssential},
		{10, msr::aggb::kSegmentDefault},
	});
	collector.SetIncompleteFrameHoldTimeoutNs(100'000'000ULL);
	collector.SetFrameRecordingEnabled(true);
	const msr::TimestampNs t0{0};
	const msr::TimestampNs tLate{200'000'000ULL};
	collector.OnEvent(MakePresentMeasurement(msr::StreamId{1}, msr::GroupId{1}, 1.0, t0));
	EmitPresentWithoutEndTriplet_(collector, msr::GroupId{2}, t0, 2.0, 0.5, 0xBEEFULL);

	REQUIRE(collector.Records().empty());
	collector.OnEvent(MakeSegmentSample(msr::StreamId{10}, 42.0, tLate));

	REQUIRE(collector.Records().size() == 2);
	REQUIRE(agg::PresentStartMsForStream(collector.Records()[0], msr::StreamId{1}) == Catch::Approx(1.0));
	REQUIRE_FALSE(agg::FrameFieldScalar(collector.Records()[0], msr::StreamId{3}).has_value());
	REQUIRE_FALSE(agg::FrameFieldU64(collector.Records()[0], msr::StreamId{4}).has_value());
	REQUIRE(agg::PresentStartMsForStream(collector.Records()[1], msr::StreamId{1}) == Catch::Approx(2.0));
}

TEST_CASE("FrameRecordCollector ClearFrameRecordingState retains associated metrics", "[unit][ci][frame_record]")
{
	std::unordered_map<std::uint32_t, std::string> idMap{
		{10, "#cpu_util_percent"},
	};
	agg::FrameRecordCollector collector;
	SetCollectorIdMap(collector, std::move(idMap));
	BindSegmentTelemetry_(collector, 10);
	collector.OnEvent(MakePresentMeasurement(msr::StreamId{10}, msr::GroupId{}, 55.0));
	collector.ClearFrameRecordingState();
	collector.SetFrameRecordingEnabled(true);
	std::unordered_map<std::uint32_t, std::string> presentMap{
		{1, "#present_start_ms"},
		{2, "#present_end_ms"},
	};
	collector.SetStreamIdToCatalogId(std::move(presentMap));
	collector.SetStreamAggregationBindings({
		{1, msr::aggb::kFrameEssentialAnchor},
		{2, msr::aggb::kFrameEssential},
		{10, msr::aggb::kSegmentDefault},
	});
	collector.OnEvent(MakePresentMeasurement(msr::StreamId{1}, msr::GroupId{1}, 0.0));
	collector.OnEvent(MakePresentMeasurement(msr::StreamId{2}, msr::GroupId{1}, 1.0));
	REQUIRE(collector.Records().size() == 1);
	REQUIRE(msr::StreamPayloadAsDouble(collector.Records()[0].associatedMetrics.at(msr::StreamId{10})) ==
			Catch::Approx(55.0));
}

TEST_CASE("FrameRecordCollector concurrent segment samples", "[unit][ci][frame_record]")
{
	agg::FrameRecordCollector collector;
	const msr::StreamId streamId{50};
	collector.SetStreamAggregationBindings({{streamId.value, msr::aggb::kSegmentDefault}});
	collector.SetStreamIdToCatalogId({{streamId.value, "#seg_metric"}});
	collector.SetFrameRecordingEnabled(true);

	constexpr int kThreads = 8;
	constexpr int kSamplesPerThread = 200;
	std::barrier start{kThreads + 1};
	std::vector<std::thread> threads;
	for (int t = 0; t < kThreads; ++t) {
		threads.emplace_back([&, t] {
			start.arrive_and_wait();
			for (int i = 0; i < kSamplesPerThread; ++i) {
				collector.OnEvent(MakeConcurrentSegmentSample(streamId, static_cast<double>(t * 1000 + i),
															  msr::TimestampNs{static_cast<std::uint64_t>(i)}));
			}
		});
	}
	start.arrive_and_wait();
	for (std::thread& thread : threads) {
		thread.join();
	}

	REQUIRE_NOTHROW(collector.Records());
}

TEST_CASE("FrameRecordCollector concurrent OnEvent and binding mutation", "[unit][ci][frame_record]")
{
	agg::FrameRecordCollector collector;
	const msr::StreamId streamId{51};
	std::atomic<bool> stop{false};

	std::thread mutator([&] {
		while (!stop.load(std::memory_order_relaxed)) {
			collector.SetStreamAggregationBindings({{streamId.value, msr::aggb::kSegmentDefault}});
			collector.SetStreamIdToCatalogId({{streamId.value, "#mut"}});
			collector.SetFrameRecordingEnabled(true);
		}
	});

	std::vector<std::thread> producers;
	for (int t = 0; t < 6; ++t) {
		producers.emplace_back([&] {
			for (int i = 0; i < 300; ++i) {
				collector.OnEvent(MakeConcurrentSegmentSample(streamId, 1.0, msr::TimestampNs{}));
			}
		});
	}
	for (std::thread& thread : producers) {
		thread.join();
	}
	stop.store(true);
	mutator.join();
	REQUIRE_NOTHROW(collector.Records());
}
