// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Aggregation/SegmentSummaryAccumulator.h>

#include <Measurement/StreamEvent.h>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

namespace pmon::lin::agg {
namespace msr = pmon::lin::msr;

class StreamStatsRollup_
{
public:
	void Observe(const double value)
	{
		sum_ += value;
		++count_;
		min_ = std::min(min_, value);
		max_ = std::max(max_, value);
		samples_.push_back(value);
	}

	[[nodiscard]] bool HasSamples() const { return count_ > 0; }

	[[nodiscard]] StreamStats Finalize() const
	{
		StreamStats stats{};
		if (count_ == 0) {
			return stats;
		}
		stats.sampleCount = count_;
		stats.min = min_;
		stats.max = max_;
		stats.mean = sum_ / static_cast<double>(count_);
		if (samples_.empty()) {
			return stats;
		}
		std::vector<double> sorted = samples_;
		std::ranges::sort(sorted);
		const auto percentile = [&sorted](const double p) -> double {
			const double rank = p * static_cast<double>(sorted.size() - 1);
			const std::size_t low = static_cast<std::size_t>(rank);
			const std::size_t high = std::min(low + 1, sorted.size() - 1);
			const double weight = rank - static_cast<double>(low);
			return sorted[low] * (1.0 - weight) + sorted[high] * weight;
		};
		for (const double fraction : StreamStatsPercentileFractions()) {
			stats.percentiles.emplace(fraction, percentile(fraction));
		}
		return stats;
	}
private:
	double sum_ = 0.0;
	std::size_t count_ = 0;
	double min_ = std::numeric_limits<double>::infinity();
	double max_ = -std::numeric_limits<double>::infinity();
	std::vector<double> samples_;
};

struct SegmentSummaryAccumulator::RollupsState_
{
	std::unordered_map<msr::StreamId, StreamStatsRollup_> byStream;
};

SegmentSummaryAccumulator::SegmentSummaryAccumulator()
	: rollups_(std::make_unique<RollupsState_>())
{}

SegmentSummaryAccumulator::~SegmentSummaryAccumulator() = default;

void SegmentSummaryAccumulator::SetStreamAggregationBindings(
	std::unordered_map<std::uint32_t, msr::StreamAggregationBinding> streamIdToBinding)
{
	const std::lock_guard lock(eventMutex_);
	streamIdToBinding_ = std::move(streamIdToBinding);
}

void SegmentSummaryAccumulator::SetStreamIdToCatalogId(
	std::unordered_map<std::uint32_t, std::string> streamIdToCatalogId)
{
	const std::lock_guard lock(eventMutex_);
	streamIdToCatalogId_ = std::move(streamIdToCatalogId);
}

void SegmentSummaryAccumulator::SetStreamIdToValueFormat(
	std::unordered_map<std::uint32_t, msr::StreamValueFormat> streamIdToValueFormat)
{
	const std::lock_guard lock(eventMutex_);
	streamIdToValueFormat_ = std::move(streamIdToValueFormat);
}

void SegmentSummaryAccumulator::Clear()
{
	const std::lock_guard lock(eventMutex_);
	rollups_->byStream.clear();
	completedFrameCount_ = 0;
}

void SegmentSummaryAccumulator::SetRecordingEnabled(const bool enabled)
{
	const std::lock_guard lock(eventMutex_);
	recordingEnabled_ = enabled;
}

void SegmentSummaryAccumulator::SetSessionWallSeconds(const double seconds)
{
	const std::lock_guard lock(eventMutex_);
	sessionWallSeconds_ = seconds;
}

void SegmentSummaryAccumulator::SetCompletedFrameCount(const std::size_t count)
{
	const std::lock_guard lock(eventMutex_);
	completedFrameCount_ = count;
}

const msr::StreamAggregationBinding* SegmentSummaryAccumulator::BindingFor_(const msr::StreamId streamId) const
{
	const auto it = streamIdToBinding_.find(streamId.value);
	if (it == streamIdToBinding_.end()) {
		return nullptr;
	}
	return &it->second;
}

void SegmentSummaryAccumulator::Observe_(const msr::StreamId streamId, const double value)
{
	rollups_->byStream[streamId].Observe(value);
}

void SegmentSummaryAccumulator::OnEvent(const msr::StreamEvent& event)
{
	const std::lock_guard lock(eventMutex_);
	if (!recordingEnabled_) {
		return;
	}
	const msr::StreamAggregationBinding* binding = BindingFor_(event.streamId);
	if (binding == nullptr || !binding->segmentSampleEachEvent) {
		return;
	}
	const std::optional<double> scalar = msr::StreamPayloadAsDouble(event.value);
	if (!scalar) {
		return;
	}
	Observe_(event.streamId, *scalar);
}

SegmentSummary SegmentSummaryAccumulator::BuildSummary() const
{
	const std::lock_guard lock(eventMutex_);
	SegmentSummary summary{};
	summary.context.segmentWallSeconds = sessionWallSeconds_;
	summary.context.completedFrameCount = completedFrameCount_;
	summary.catalogByStreamId.reserve(streamIdToCatalogId_.size());
	for (const auto& [streamValue, catalogId] : streamIdToCatalogId_) {
		summary.catalogByStreamId.emplace(msr::StreamId{streamValue}, catalogId);
		const auto formatIt = streamIdToValueFormat_.find(streamValue);
		if (formatIt != streamIdToValueFormat_.end()) {
			summary.valueFormatByStreamId.emplace(msr::StreamId{streamValue}, formatIt->second);
		}
	}
	summary.byStream.reserve(rollups_->byStream.size());
	for (const auto& [streamId, rollup] : rollups_->byStream) {
		if (!rollup.HasSamples()) {
			continue;
		}
		summary.byStream.emplace(streamId, rollup.Finalize());
	}
	return summary;
}
} // namespace pmon::lin::agg
