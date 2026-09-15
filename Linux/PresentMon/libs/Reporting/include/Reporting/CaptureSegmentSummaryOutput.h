// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Aggregation/SegmentSummary.h>

#include <filesystem>
#include <iostream>
#include <optional>

namespace pmon::lin::rpt {
struct CaptureSegmentSummaryOutputOptions
{
	std::filesystem::path outNameBase;
	std::optional<unsigned> segmentIndex;
	bool writeSummaryFile = false;
};

void WriteCaptureSegmentSummary(const agg::SegmentSummary& summary, const CaptureSegmentSummaryOutputOptions& options,
								std::ostream& out = std::cout);
} // namespace pmon::lin::rpt
