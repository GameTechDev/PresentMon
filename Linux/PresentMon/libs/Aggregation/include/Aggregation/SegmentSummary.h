// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Measurement/StreamEvent.h>
#include <Measurement/StreamValueFormat.h>

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace pmon::lin::agg {
struct StreamStats
{
	std::size_t sampleCount = 0;
	std::optional<double> min;
	std::optional<double> max;
	std::optional<double> mean;
	/// Value at each requested fraction in [0, 1] (key 0.01 → 1st percentile).
	std::map<double, double> percentiles;
};

struct SegmentContext
{
	std::uint64_t segmentStartNs = 0;
	double segmentWallSeconds = 0.0;
	std::size_t completedFrameCount = 0;
	std::string errorMessage;
};

struct SegmentSummary
{
	SegmentContext context;
	std::unordered_map<pmon::lin::msr::StreamId, StreamStats> byStream;
	/// Catalog id for each subscribed stream (labels / reporting lookup).
	std::unordered_map<pmon::lin::msr::StreamId, std::string> catalogByStreamId;
	std::unordered_map<pmon::lin::msr::StreamId, pmon::lin::msr::StreamValueFormat> valueFormatByStreamId;
};

[[nodiscard]] const StreamStats* LookupStreamStats(const SegmentSummary& summary, const std::string& catalogId);
[[nodiscard]] std::size_t PresentFrameCount(const SegmentSummary& summary);
/// Fractions in [0, 1] finalized into each {@link StreamStats::percentiles} (1, 5, 10, 90, 95, 99 %).
[[nodiscard]] const std::vector<double>& StreamStatsPercentileFractions();
} // namespace pmon::lin::agg
