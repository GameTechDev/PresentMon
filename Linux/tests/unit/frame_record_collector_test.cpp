// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Aggregation/FrameRecordCollector.h>
#include <Aggregation/FrameRecord.h>
#include <Measurement/StreamAggregationBinding.h>
#include <Measurement/StreamEvent.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <string>
#include <unordered_map>
#include <utility>

namespace msr = pmon::lin::msr;
namespace agg = pmon::lin::agg;

namespace {
msr::StreamEvent MakePresentMeasurement(const msr::StreamId streamId, const msr::GroupId groupId, const double ms)
{
	return msr::StreamEvent{.groupId = groupId, .streamId = streamId, .value = ms};
}

msr::StreamEvent MakeSwapchainHandle(const msr::StreamId streamId, const msr::GroupId groupId,
									 const std::uint64_t handle)
{
	return msr::StreamEvent{.groupId = groupId,
							.streamId = streamId,
							.value = msr::StreamPayload{std::in_place_type<std::uint64_t>, handle}};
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

agg::FrameRecordCollector MakeCollector(std::unordered_map<std::uint32_t, std::string> idMap)
{
	agg::FrameRecordCollector collector;
	collector.SetStreamIdToCatalogId(std::move(idMap));
	return collector;
}
} // namespace

TEST_CASE("FrameRecordCollector correlates present start and time-in-present without end stream", "[unit][ci][frame_record]")
{
	std::unordered_map<std::uint32_t, std::string> idMap{
		{1, "#present_start_ms"},
		{3, "#time_in_present_ms"},
		{4, "#swapchain_handle"},
	};
	auto collector = MakeCollector(std::move(idMap));
	BindPresentWithoutEnd_(collector);
	collector.SetFrameRecordingEnabled(true);
	const msr::GroupId group{1};
	collector.OnEvent(MakePresentMeasurement(msr::StreamId{1}, group, 0.9));
	collector.OnEvent(MakePresentMeasurement(msr::StreamId{3}, group, 0.1));
	collector.OnEvent(MakeSwapchainHandle(msr::StreamId{4}, group, 0xABCULL));

	REQUIRE(collector.Records().size() == 1);
	const agg::FrameRecord& record = collector.Records()[0];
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
	auto collector = MakeCollector(std::move(idMap));
	BindPresentTriplet_(collector);
	collector.SetFrameRecordingEnabled(true);
	const msr::GroupId group{1};
	collector.OnEvent(MakePresentMeasurement(msr::StreamId{1}, group, 0.9));
	collector.OnEvent(MakePresentMeasurement(msr::StreamId{3}, group, 0.1));
	collector.OnEvent(MakeSwapchainHandle(msr::StreamId{4}, group, 0xABCULL));
	collector.OnEvent(MakePresentMeasurement(msr::StreamId{2}, group, 1.0));

	REQUIRE(collector.Records().size() == 1);
	const agg::FrameRecord& record = collector.Records()[0];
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
	auto collector = MakeCollector(std::move(idMap));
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
	auto collector = MakeCollector(std::move(idMap));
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

TEST_CASE("FrameRecordCollector merges frame fields within one group", "[unit][ci][frame_record]")
{
	std::unordered_map<std::uint32_t, std::string> idMap{
		{1, "#present_start_ms"},
		{2, "#present_end_ms"},
		{3, "#time_in_present_ms"},
		{4, "#swapchain_handle"},
	};
	auto collector = MakeCollector(std::move(idMap));
	BindPresentTriplet_(collector);
	collector.SetFrameRecordingEnabled(true);
	const msr::GroupId group{5};
	collector.OnEvent(MakePresentMeasurement(msr::StreamId{1}, group, 0.9));
	collector.OnEvent(MakePresentMeasurement(msr::StreamId{3}, group, 0.1));
	collector.OnEvent(MakeSwapchainHandle(msr::StreamId{4}, group, 0xABCULL));
	collector.OnEvent(MakePresentMeasurement(msr::StreamId{2}, group, 1.0));

	REQUIRE(collector.Records().size() == 1);
	const agg::FrameRecord& record = collector.Records()[0];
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
	auto collector = MakeCollector(std::move(idMap));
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
	auto collector = MakeCollector(std::move(idMap));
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

TEST_CASE("FrameRecordCollector ClearFrameRecordingState retains associated metrics", "[unit][ci][frame_record]")
{
	std::unordered_map<std::uint32_t, std::string> idMap{
		{10, "#cpu_util_percent"},
	};
	auto collector = MakeCollector(std::move(idMap));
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
