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

TEST_CASE("session report includes fps and present stats", "[unit][ci]")
{
	agg::SegmentSummary summary{};
	summary.context.segmentWallSeconds = 2.0;
	summary.context.completedFrameCount = 120;
	summary.catalogByStreamId.emplace(msr::StreamId{1}, "#time_in_present_ms");
	agg::StreamStats presentEnd{};
	presentEnd.sampleCount = 120;
	summary.byStream.emplace(msr::StreamId{1}, presentEnd);
	summary.catalogByStreamId.emplace(msr::StreamId{2}, "#presented_frame_time");
	agg::StreamStats frametime{};
	frametime.mean = 16.667;
	frametime.min = 16.0;
	frametime.max = 17.0;
	summary.byStream.emplace(msr::StreamId{2}, frametime);

	const std::string text = rpt::FormatSessionReport(summary);
	REQUIRE(text.contains("fps_avg"));
	REQUIRE(text.contains("60.00"));
	REQUIRE(text.contains("presents / session wall"));
	REQUIRE(text.contains("frametime_ms_avg"));
	REQUIRE(text.contains("frametime_ms_min"));
	REQUIRE(text.contains("frametime_ms_max"));
	REQUIRE_FALSE(text.contains("mean_present_ms"));
	REQUIRE_FALSE(text.contains("display_latency"));
}

TEST_CASE("session report surfaces capture errors", "[unit][ci]")
{
	agg::SegmentSummary summary{};
	summary.context.errorMessage = "timeout waiting for presents";
	const std::string text = rpt::FormatSessionReport(summary);
	REQUIRE(text.starts_with("error: timeout"));
}

TEST_CASE("session report includes telemetry summary lines when present", "[unit][ci]")
{
	agg::SegmentSummary summary{};
	summary.context.segmentWallSeconds = 1.0;
	summary.catalogByStreamId.emplace(msr::StreamId{10}, "#time_in_present_ms");
	summary.byStream.emplace(msr::StreamId{10}, agg::StreamStats{.sampleCount = 1});
	agg::StreamStats gpuStats{};
	gpuStats.sampleCount = 2;
	gpuStats.mean = 82.75;
	gpuStats.max = 90.0;
	summary.catalogByStreamId.emplace(msr::StreamId{20}, "#gpu_util_percent");
	summary.byStream.emplace(msr::StreamId{20}, gpuStats);

	const std::string text = rpt::FormatSessionReport(summary);
	REQUIRE(text.contains("gpu_util_pct_avg"));
	REQUIRE(text.contains("82.75"));
	REQUIRE(text.contains("gpu_util_pct_max"));
	REQUIRE(text.contains("90.00"));
}
