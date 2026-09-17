// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Aggregation/SegmentSummary.h>
#include <Reporting/SessionReportWriter.h>

#include <Measurement/StreamEvent.h>

#include <catch2/catch_test_macros.hpp>

#include <string>

namespace agg = pmon::lin::agg;
namespace msr = pmon::lin::msr;
namespace rpt = pmon::lin::rpt;

TEST_CASE("FormatSessionReport includes present stats without RAPL permission lines", "[unit][ci][isolated][reporting]")
{
	agg::SegmentSummary summary{};
	summary.context.segmentWallSeconds = 1.0;
	summary.context.completedFrameCount = 1;
	summary.catalogByStreamId.emplace(msr::StreamId{1}, "#time_in_present_ms");
	agg::StreamStats presentEndStats{};
	presentEndStats.sampleCount = 1;
	presentEndStats.min = 0.0;
	presentEndStats.max = 0.0;
	presentEndStats.mean = 0.0;
	summary.byStream.emplace(msr::StreamId{1}, presentEndStats);

	const std::string text = rpt::FormatSessionReport(summary);
	REQUIRE(text.contains("fps_avg"));
	REQUIRE_FALSE(text.contains("cpu_power_w:         unavailable"));
}
