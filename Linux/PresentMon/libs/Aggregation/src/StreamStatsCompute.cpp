// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Aggregation/StreamStatsCompute.h>

#include <algorithm>
#include <cstddef>

namespace pmon::lin::agg {
StreamStats ComputeStreamStats(std::vector<double> samples)
{
	StreamStats stats{};
	if (samples.empty()) {
		return stats;
	}
	double sum = 0.0;
	double min = samples.front();
	double max = samples.front();
	for (const double value : samples) {
		sum += value;
		min = std::min(min, value);
		max = std::max(max, value);
	}
	stats.sampleCount = samples.size();
	stats.min = min;
	stats.max = max;
	stats.mean = sum / (double)samples.size();
	std::ranges::sort(samples);
	const auto percentile = [&samples](const double p) -> double {
		const double rank = p * (double)(samples.size() - 1);
		const std::size_t low = (std::size_t)rank;
		const std::size_t high = std::min(low + 1, samples.size() - 1);
		const double weight = rank - (double)low;
		return samples[low] * (1.0 - weight) + samples[high] * weight;
	};
	for (const double fraction : StreamStatsPercentileFractions()) {
		stats.percentiles.emplace(fraction, percentile(fraction));
	}
	return stats;
}

StreamStats ComputeStreamStats(const std::span<const double> samples)
{
	return ComputeStreamStats(std::vector<double>(samples.begin(), samples.end()));
}
} // namespace pmon::lin::agg
