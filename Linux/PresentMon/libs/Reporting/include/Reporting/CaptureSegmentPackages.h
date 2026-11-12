// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Aggregation/FrameRecord.h>
#include <Measurement/StreamCatalog.h>

#include <cstdint>
#include <string>
#include <vector>

namespace pmon::lin::rpt {
struct CaptureSegmentFramePackage
{
	std::uint64_t sessionStartNs = 0;
	std::vector<agg::FrameRecord> frameRecords;
	std::vector<pmon::lin::msr::CatalogStreamEntry> frameExportCatalog;
	/// When true, keep columns that never sampled in this capture (cells written as NA).
	bool allFrameCsvColumns = false;
	/// When true, keep first-swapchain rows that have no between-presents interval.
	bool keepFirstFrame = false;
	std::string errorMessage;
};
} // namespace pmon::lin::rpt
