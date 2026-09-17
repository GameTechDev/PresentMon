// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Aggregation/SegmentSummary.h>
#include <Reporting/TelemetrySummaryCsvWriter.h>

#include <Measurement/StreamEvent.h>
#include <StreamFormatPresets.h>

#include <catch2/catch_test_macros.hpp>

#include <string>

namespace agg = pmon::lin::agg;
namespace msr = pmon::lin::msr;
namespace pcom = pmon::lin::pcom;
namespace rpt = pmon::lin::rpt;

TEST_CASE("FormatTelemetrySummaryCsv emits catalog metric rows", "[unit][ci][isolated][reporting]")
{
	agg::SegmentSummary summary{};
	agg::StreamStats cpuStats{};
	cpuStats.sampleCount = 1;
	cpuStats.mean = 50.0;
	cpuStats.max = 50.0;
	summary.catalogByStreamId.emplace(msr::StreamId{1}, "#cpu_util_percent");
	summary.byStream.emplace(msr::StreamId{1}, cpuStats);

	const std::string csv = rpt::FormatTelemetrySummaryCsv(summary);
	REQUIRE(csv.starts_with(
		"metric,mean,max,percentile_1,percentile_5,percentile_10,percentile_90,percentile_95,percentile_99\n"));
	REQUIRE(csv.contains("#cpu_util_percent"));
}

TEST_CASE("FormatTelemetrySummaryCsv converts byte metrics to gib", "[unit][ci][isolated][reporting]")
{
	agg::SegmentSummary summary{};
	agg::StreamStats vramStats{};
	vramStats.sampleCount = 1;
	vramStats.mean = 1024.0 * 1024.0 * 1024.0;
	vramStats.max = vramStats.mean;
	summary.catalogByStreamId.emplace(msr::StreamId{3}, "#vram_used_bytes");
	summary.byStream.emplace(msr::StreamId{3}, vramStats);
	summary.valueFormatByStreamId.emplace(msr::StreamId{3}, pcom::fmt::kBytesExportGibi);

	const std::string csv = rpt::FormatTelemetrySummaryCsv(summary);
	REQUIRE(csv.contains("#vram_used_bytes"));
	REQUIRE(csv.contains("1.000"));
}
