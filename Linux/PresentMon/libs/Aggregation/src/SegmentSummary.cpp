// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Aggregation/SegmentSummary.h>

namespace pmon::lin::agg {
const std::vector<double>& StreamStatsPercentileFractions()
{
	static const std::vector<double> kFractions{0.01, 0.05, 0.10, 0.90, 0.95, 0.99};
	return kFractions;
}

const StreamStats* LookupStreamStats(const SegmentSummary& summary, const std::string& catalogId)
{
	for (const auto& [streamId, catalog] : summary.catalogByStreamId) {
		if (catalog != catalogId) {
			continue;
		}
		const auto statsIt = summary.byStream.find(streamId);
		if (statsIt != summary.byStream.end()) {
			return &statsIt->second;
		}
	}
	return nullptr;
}

std::size_t PresentFrameCount(const SegmentSummary& summary) { return summary.context.completedFrameCount; }
} // namespace pmon::lin::agg
