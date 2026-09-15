// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Aggregation/SegmentSummary.h>

#include <optional>
#include <ostream>
#include <string>

namespace pmon::lin::rpt {
struct TelemetrySummaryCsvOptions
{
	std::optional<std::string> outputPath;
};

[[nodiscard]] std::string FormatTelemetrySummaryCsv(const agg::SegmentSummary& summary);

void WriteTelemetrySummaryCsv(const agg::SegmentSummary& summary, const TelemetrySummaryCsvOptions& options,
							  std::ostream* out = nullptr);
} // namespace pmon::lin::rpt
