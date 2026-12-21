// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Aggregation/SegmentSummary.h>

#include <span>
#include <vector>

namespace pmon::lin::agg {
/// Computes {@link StreamStats} from `samples` using the same mean/min/max/percentile rules as the segment
/// summary (linear interpolation between ranks). Empty input yields a zeroed stats object.
[[nodiscard]] StreamStats ComputeStreamStats(std::span<const double> samples);
/// Overload that copies `samples` into a mutable buffer for an in-place sort of percentiles.
[[nodiscard]] StreamStats ComputeStreamStats(std::vector<double> samples);
} // namespace pmon::lin::agg
