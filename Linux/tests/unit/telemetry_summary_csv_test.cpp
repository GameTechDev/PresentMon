// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Aggregation/SegmentSummary.h>
#include <Reporting/TelemetrySummaryCsvWriter.h>

#include <Measurement/StreamEvent.h>

#include <catch2/catch_test_macros.hpp>

#include <sstream>
#include <string>

namespace agg = pmon::lin::agg;
namespace msr = pmon::lin::msr;
namespace rpt = pmon::lin::rpt;

TEST_CASE("FormatTelemetrySummaryCsv formats stream stats from segment summary", "[unit][ci][telemetry][reporting]")
{
	agg::SegmentSummary summary{};
	agg::StreamStats cpuStats{};
	cpuStats.sampleCount = 2;
	cpuStats.mean = 20.0;
	cpuStats.max = 30.0;
	cpuStats.percentiles.emplace(0.99, 29.0);
	cpuStats.percentiles.emplace(0.01, 11.0);
	summary.catalogByStreamId.emplace(msr::StreamId{1}, "#cpu_util_percent");
	summary.byStream.emplace(msr::StreamId{1}, cpuStats);

	const std::string csv = rpt::FormatTelemetrySummaryCsv(summary);
	REQUIRE(csv.starts_with(
		"metric,mean,max,percentile_1,percentile_5,percentile_10,percentile_90,percentile_95,percentile_99\n"));
	REQUIRE(csv.contains("#cpu_util_percent"));
	REQUIRE(csv.contains("20.000"));
}

TEST_CASE("FormatTelemetrySummaryCsv returns empty when capture failed", "[unit][ci][telemetry][reporting]")
{
	agg::SegmentSummary summary{};
	summary.context.errorMessage = "layer missing";
	REQUIRE(rpt::FormatTelemetrySummaryCsv(summary).empty());
}

TEST_CASE("WriteTelemetrySummaryCsv writes to stream when formatting succeeds", "[unit][ci][telemetry][reporting]")
{
	agg::SegmentSummary summary{};
	agg::StreamStats gpuStats{};
	gpuStats.sampleCount = 1;
	gpuStats.mean = 55.0;
	gpuStats.max = 55.0;
	summary.catalogByStreamId.emplace(msr::StreamId{2}, "#gpu_util_percent");
	summary.byStream.emplace(msr::StreamId{2}, gpuStats);

	std::ostringstream out;
	rpt::WriteTelemetrySummaryCsv(summary, rpt::TelemetrySummaryCsvOptions{}, &out);
	REQUIRE(out.str().contains("#gpu_util_percent"));
}
