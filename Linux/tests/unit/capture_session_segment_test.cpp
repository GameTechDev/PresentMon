// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "CaptureSessionSegment.h"

#include <Measurement/StreamAggregationBinding.h>
#include <Measurement/StreamEvent.h>

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <barrier>
#include <chrono>
#include <cstdint>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace msr = pmon::lin::msr;
namespace ses = pmon::lin::ses;
namespace agg = pmon::lin::agg;

namespace {
msr::StreamEvent SegmentSample(const msr::StreamId streamId, const double value)
{
	return msr::StreamEvent{.streamId = streamId, .value = value};
}
} // namespace

TEST_CASE("CaptureSessionSegment concurrent collector delivery and BindStreamCatalog",
		  "[unit][ci][capture_session_segment]")
{
	ses::CaptureSessionSegment segment;
	const std::uint32_t streamIdValue = 80;
	const msr::StreamId streamId{streamIdValue};

	std::unordered_map<std::uint32_t, std::string> catalog{{streamIdValue, "#segment_metric"}};
	std::unordered_map<std::uint32_t, msr::StreamAggregationBinding> bindings{
		{streamIdValue, msr::aggb::kSegmentDefault}};

	std::atomic<bool> stop{false};
	std::thread mutator([&] {
		while (!stop.load(std::memory_order_relaxed)) {
			segment.BindStreamCatalog(catalog, bindings, {});
			std::this_thread::sleep_for(std::chrono::microseconds(20));
		}
	});

	constexpr int kThreads = 8;
	constexpr int kEventsPerThread = 200;
	std::barrier start{kThreads + 1};
	std::vector<std::thread> producers;
	for (int t = 0; t < kThreads; ++t) {
		producers.emplace_back([&, t] {
			start.arrive_and_wait();
			for (int i = 0; i < kEventsPerThread; ++i) {
				const msr::StreamEvent event = SegmentSample(streamId, static_cast<double>(i + t));
				segment.FrameCollector().OnEvent(event);
				segment.SummaryAccumulator().OnEvent(event);
			}
		});
	}
	start.arrive_and_wait();
	for (std::thread& thread : producers) {
		thread.join();
	}
	stop.store(true);
	mutator.join();

	REQUIRE_NOTHROW(segment.RecordingEnabled());
}

TEST_CASE("CaptureSessionSegment independent collectors accumulate segment samples when recording",
		  "[unit][ci][capture_session_segment]")
{
	ses::CaptureSessionSegment segment;
	const std::uint32_t streamIdValue = 90;
	const msr::StreamId streamId{streamIdValue};
	std::unordered_map<std::uint32_t, std::string> catalog{{streamIdValue, "#segment_telemetry"}};
	std::unordered_map<std::uint32_t, msr::StreamAggregationBinding> bindings{
		{streamIdValue, msr::aggb::kSegmentDefault}};
	segment.BindStreamCatalog(catalog, bindings, {});

	segment.FrameCollector().SetFrameRecordingEnabled(true);
	segment.SummaryAccumulator().SetRecordingEnabled(true);

	const msr::StreamEvent sample = SegmentSample(streamId, 3.5);
	segment.FrameCollector().OnEvent(sample);
	segment.SummaryAccumulator().OnEvent(sample);

	const agg::SegmentSummary summary = segment.SummaryAccumulator().BuildSummary();
	REQUIRE(summary.byStream.contains(streamId));
	REQUIRE(summary.byStream.at(streamId).sampleCount >= 1);
}
