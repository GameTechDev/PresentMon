// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Aggregation/SegmentSummary.h>

#include <optional>
#include <ostream>
#include <string>

namespace pmon::lin::rpt {
struct ReportOptions
{
	std::optional<std::string> outputPath;
};

[[nodiscard]] std::string FormatSessionReport(const agg::SegmentSummary& summary);

void WriteSessionReport(const agg::SegmentSummary& summary, const ReportOptions& options, std::ostream& out);
} // namespace pmon::lin::rpt
