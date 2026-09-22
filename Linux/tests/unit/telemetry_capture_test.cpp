// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Aggregation/SegmentSummary.h>
#include <Aggregation/SegmentSummaryAccumulator.h>
#include <Measurement/StreamAggregationBinding.h>
#include <Measurement/StreamEvent.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <atomic>
#include <chrono>
#include <thread>
#include <vector>

namespace agg = pmon::lin::agg;
namespace msr = pmon::lin::msr;

namespace {
msr::StreamEvent MakeScalarEvent(const msr::StreamId streamId, const msr::GroupId groupId, const double value)
{
	return msr::StreamEvent{.groupId = groupId, .streamId = streamId, .value = value};
}

msr::StreamEvent MakePresentEvent(const msr::StreamId streamId, const msr::GroupId groupId, const double ms)
{
	return msr::StreamEvent{.groupId = groupId, .streamId = streamId, .value = ms};
}
} // namespace

TEST_CASE("SegmentSummaryAccumulator aggregates telemetry stream stats", "[unit][ci][telemetry]")
{
	agg::SegmentSummaryAccumulator accumulator;
	accumulator.SetStreamIdToCatalogId({{1, "#cpu_util_percent"}, {2, "#system_ram_used_bytes"}});
	accumulator.SetStreamAggregationBindings({
		{1, msr::aggb::kSegmentDefault},
		{2, msr::aggb::kSegmentDefault},
	});
	accumulator.SetRecordingEnabled(true);
	accumulator.OnEvent(MakeScalarEvent(msr::StreamId{1}, msr::GroupId{0}, 10.0));
	accumulator.OnEvent(MakeScalarEvent(msr::StreamId{2}, msr::GroupId{0}, 100.0));
	accumulator.OnEvent(MakeScalarEvent(msr::StreamId{1}, msr::GroupId{0}, 30.0));
	accumulator.OnEvent(MakeScalarEvent(msr::StreamId{2}, msr::GroupId{0}, 200.0));
	accumulator.OnEvent(MakeScalarEvent(msr::StreamId{1}, msr::GroupId{0}, 50.0));

	const agg::SegmentSummary summary = accumulator.BuildSummary();
	REQUIRE(summary.byStream.at(msr::StreamId{1}).sampleCount == 3);
	const agg::StreamStats* cpu = agg::LookupStreamStats(summary, "#cpu_util_percent");
	REQUIRE(cpu != nullptr);
	REQUIRE_THAT(*cpu->mean, Catch::Matchers::WithinAbs(30.0, 1e-9));
	REQUIRE(cpu->max == 50.0);
	REQUIRE(cpu->percentiles.contains(0.01));
	REQUIRE(cpu->percentiles.contains(0.05));
	REQUIRE(cpu->percentiles.contains(0.10));
	REQUIRE(cpu->percentiles.contains(0.90));
	REQUIRE(cpu->percentiles.contains(0.95));
	REQUIRE(cpu->percentiles.contains(0.99));
	REQUIRE(cpu->percentiles.size() == agg::StreamStatsPercentileFractions().size());
	REQUIRE(cpu->percentiles.at(0.01) < cpu->percentiles.at(0.99));
	const agg::StreamStats* ram = agg::LookupStreamStats(summary, "#system_ram_used_bytes");
	REQUIRE(ram != nullptr);
	REQUIRE(*ram->mean == 150.0);
}

TEST_CASE("SegmentSummaryAccumulator rolls present streams into byStream", "[unit][ci][telemetry]")
{
	agg::SegmentSummaryAccumulator accumulator;
	accumulator.SetStreamIdToCatalogId(
		{{1, "#present_start_ms"}, {2, "#present_end_ms"}, {3, "#time_in_present_ms"}, {5, "#presented_frame_time"}});
	accumulator.SetStreamAggregationBindings({
		{1, msr::aggb::kFrameEssentialAnchor},
		{2, msr::aggb::kFrameEssential},
		{3, msr::aggb::kFrameEssentialSegmentSample},
		{5, msr::aggb::kSegmentDefault},
	});
	accumulator.SetRecordingEnabled(true);
	accumulator.SetSessionWallSeconds(1.0);
	const double frameMs = 16.0 + 2.0 / 3.0;
	for (int i = 0; i < 60; ++i) {
		const msr::GroupId group{static_cast<std::uint32_t>(i + 1)};
		const double startMs = static_cast<double>(i) * frameMs;
		accumulator.OnEvent(MakePresentEvent(msr::StreamId{3}, group, frameMs));
		if (i > 0) {
			accumulator.OnEvent(MakeScalarEvent(msr::StreamId{5}, msr::GroupId{0}, frameMs));
		}
	}
	accumulator.SetCompletedFrameCount(60);
	const agg::SegmentSummary summary = accumulator.BuildSummary();
	REQUIRE(agg::PresentFrameCount(summary) == 60);
	const agg::StreamStats* timeInPresent = agg::LookupStreamStats(summary, "#time_in_present_ms");
	REQUIRE(timeInPresent != nullptr);
	REQUIRE(timeInPresent->mean.has_value());
	REQUIRE(*timeInPresent->mean > 16.0);
	const agg::StreamStats* frametime = agg::LookupStreamStats(summary, "#presented_frame_time");
	REQUIRE(frametime != nullptr);
	REQUIRE(frametime->sampleCount == 59);
}

TEST_CASE("SegmentSummaryAccumulator omits streams with no samples", "[unit][ci][telemetry]")
{
	agg::SegmentSummaryAccumulator accumulator;
	accumulator.SetRecordingEnabled(true);
	const agg::SegmentSummary summary = accumulator.BuildSummary();
	REQUIRE(summary.byStream.empty());
	REQUIRE(agg::LookupStreamStats(summary, "#cpu_util_percent") == nullptr);
}

TEST_CASE("SegmentSummaryAccumulator concurrent observe and BuildSummary", "[unit][ci][telemetry]")
{
	agg::SegmentSummaryAccumulator accumulator;
	const msr::StreamId streamId{60};
	accumulator.SetStreamAggregationBindings({{streamId.value, msr::aggb::kSegmentDefault}});
	accumulator.SetStreamIdToCatalogId({{streamId.value, "#rollup"}});
	accumulator.SetRecordingEnabled(true);

	std::atomic<bool> stop{false};
	std::thread reader([&] {
		while (!stop.load(std::memory_order_relaxed)) {
			const agg::SegmentSummary summary = accumulator.BuildSummary();
			(void)summary;
			std::this_thread::sleep_for(std::chrono::microseconds(50));
		}
	});

	std::vector<std::thread> writers;
	for (int t = 0; t < 8; ++t) {
		writers.emplace_back([&, t] {
			for (int i = 0; i < 250; ++i) {
				accumulator.OnEvent(MakeScalarEvent(streamId, msr::GroupId{}, static_cast<double>(t + i)));
			}
		});
	}
	for (std::thread& thread : writers) {
		thread.join();
	}
	stop.store(true);
	reader.join();

	const agg::SegmentSummary finalSummary = accumulator.BuildSummary();
	REQUIRE(finalSummary.byStream.count(streamId) > 0);
}
