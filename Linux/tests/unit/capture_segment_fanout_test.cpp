// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Aggregation/FrameRecordCollector.h>
#include <Aggregation/SegmentSummaryAccumulator.h>
#include <Measurement/StreamAggregationBinding.h>
#include <Measurement/StreamEvent.h>

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace msr = pmon::lin::msr;
namespace agg = pmon::lin::agg;

namespace {
msr::StreamEvent SegmentSample(const msr::StreamId streamId, const double value, const msr::TimestampNs timestampNs)
{
	return msr::StreamEvent{.streamId = streamId, .timestampNs = timestampNs, .value = value};
}

/// Dual-aggregator fan-out helper without session or reporting dependencies.
class DualAggregationFanout
{
public:
	void OnEvent(const msr::StreamEvent& event)
	{
		const std::lock_guard lock(mutex_);
		frameCollector_.OnEvent(event);
		summaryAccumulator_.OnEvent(event);
	}

	void BindSegmentStream(const std::uint32_t streamId, const std::string& catalogId)
	{
		const std::lock_guard lock(mutex_);
		std::unordered_map<std::uint32_t, msr::StreamAggregationBinding> bindings;
		bindings.emplace(streamId, msr::aggb::kSegmentDefault);
		frameCollector_.SetStreamAggregationBindings(bindings);
		summaryAccumulator_.SetStreamAggregationBindings(bindings);
		std::unordered_map<std::uint32_t, std::string> catalog;
		catalog.emplace(streamId, catalogId);
		frameCollector_.SetStreamIdToCatalogId(catalog);
		summaryAccumulator_.SetStreamIdToCatalogId(catalog);
		frameCollector_.SetFrameRecordingEnabled(true);
		summaryAccumulator_.SetRecordingEnabled(true);
	}

	[[nodiscard]] std::size_t RecordCount() const
	{
		const std::lock_guard lock(mutex_);
		return frameCollector_.Records().size();
	}

	[[nodiscard]] agg::SegmentSummary SummarySnapshot() const
	{
		const std::lock_guard lock(mutex_);
		return summaryAccumulator_.BuildSummary();
	}

	void ClearAll()
	{
		const std::lock_guard lock(mutex_);
		frameCollector_.Clear();
		summaryAccumulator_.Clear();
	}
private:
	mutable std::mutex mutex_;
	agg::FrameRecordCollector frameCollector_;
	agg::SegmentSummaryAccumulator summaryAccumulator_;
};
} // namespace

TEST_CASE("DualAggregationFanout concurrent fan-out and snapshots", "[unit][ci][capture_segment_fanout]")
{
	DualAggregationFanout segment;
	const std::uint32_t streamId = 70;
	segment.BindSegmentStream(streamId, "#assembly_metric");

	const msr::StreamId typedStreamId{streamId};
	std::atomic<bool> stop{false};
	std::thread snapshotter([&] {
		while (!stop.load(std::memory_order_relaxed)) {
			(void)segment.RecordCount();
			(void)segment.SummarySnapshot();
			std::this_thread::sleep_for(std::chrono::microseconds(50));
		}
	});

	std::vector<std::thread> producers;
	for (int t = 0; t < 10; ++t) {
		producers.emplace_back([&, t] {
			for (int i = 0; i < 150; ++i) {
				segment.OnEvent(SegmentSample(typedStreamId, static_cast<double>(i + t), msr::TimestampNs{}));
			}
		});
	}
	for (std::thread& thread : producers) {
		thread.join();
	}
	stop.store(true);
	snapshotter.join();

	const agg::SegmentSummary summary = segment.SummarySnapshot();
	REQUIRE(summary.byStream.count(typedStreamId) > 0);
}

TEST_CASE("DualAggregationFanout concurrent Clear while producing", "[unit][ci][capture_segment_fanout]")
{
	DualAggregationFanout segment;
	segment.BindSegmentStream(71, "#clear_metric");
	const msr::StreamId streamId{71};

	std::atomic<bool> stop{false};
	std::thread clearer([&] {
		while (!stop.load(std::memory_order_relaxed)) {
			segment.ClearAll();
			std::this_thread::sleep_for(std::chrono::microseconds(50));
		}
	});

	std::vector<std::thread> producers;
	for (int t = 0; t < 4; ++t) {
		producers.emplace_back([&] {
			for (int i = 0; i < 400; ++i) {
				segment.OnEvent(SegmentSample(streamId, 2.0, msr::TimestampNs{}));
			}
		});
	}
	for (std::thread& thread : producers) {
		thread.join();
	}
	stop.store(true);
	clearer.join();
	REQUIRE_NOTHROW(segment.SummarySnapshot());
}
