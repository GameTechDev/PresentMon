// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "Aggregation/FrameRecord.h"
#include <Reporting/CaptureSegmentPackages.h>
#include <Reporting/FrameCsvWriter.h>

#include <StreamFormatPresets.h>

#include <catch2/catch_test_macros.hpp>

#include <string>

namespace agg = pmon::lin::agg;
namespace rpt = pmon::lin::rpt;
namespace msr = pmon::lin::msr;
namespace pcom = pmon::lin::pcom;

namespace {
void AddMinimalExportCatalog_(rpt::CaptureSegmentFramePackage& framePackage)
{
	framePackage.frameExportCatalog = {
		{.catalogId = "#swapchain_handle",
		 .csvColumnName = "SwapChainAddress",
		 .exportOrdinal = 100,
		 .delivery = msr::StreamDelivery::Event,
		 .streamId = msr::StreamId{1},
		 .valueFormat = pcom::fmt::kHexHandle},
		{.catalogId = "#gpu_util_percent",
		 .csvColumnName = "GPUUtilization",
		 .exportOrdinal = 1000,
		 .delivery = msr::StreamDelivery::Event,
		 .streamId = msr::StreamId{2},
		 .valueFormat = pcom::fmt::kPercentFloat},
		{.catalogId = "#gpu_power_w",
		 .csvColumnName = "GPUPower",
		 .exportOrdinal = 1100,
		 .delivery = msr::StreamDelivery::Event,
		 .streamId = msr::StreamId{3},
		 .valueFormat = pcom::fmt::kPowerWatt},
	};
}
} // namespace

TEST_CASE("FormatFrameCsv fills telemetry columns from frame associated metrics", "[unit][ci][isolated][reporting]")
{
	rpt::CaptureSegmentFramePackage framePackage{};
	framePackage.sessionStartNs = 0;
	AddMinimalExportCatalog_(framePackage);
	agg::FrameRecord frame{};
	frame.frameIndex = 0;
	frame.frameFields.emplace(msr::StreamId{1}, 0x1000ULL);
	frame.associatedMetrics.emplace(msr::StreamId{2}, 42.0);
	frame.associatedMetrics.emplace(msr::StreamId{3}, 12.5);
	framePackage.frameRecords = {frame};

	const std::string csv = rpt::FormatFrameCsv(framePackage);
	REQUIRE(csv.contains("SwapChainAddress"));
	REQUIRE(csv.contains("0x1000"));
	REQUIRE(csv.contains("42.00"));
	REQUIRE(csv.contains("12.50"));
}

TEST_CASE("FormatFrameCsv omits never-sampled telemetry columns by default", "[unit][ci][isolated][reporting]")
{
	rpt::CaptureSegmentFramePackage framePackage{};
	framePackage.sessionStartNs = 0;
	framePackage.allFrameCsvColumns = false;
	AddMinimalExportCatalog_(framePackage);
	agg::FrameRecord frame{};
	frame.frameIndex = 0;
	frame.frameFields.emplace(msr::StreamId{1}, 0x1000ULL);
	framePackage.frameRecords = {frame};

	const std::string csv = rpt::FormatFrameCsv(framePackage);
	REQUIRE(csv.contains("0x1000"));
	REQUIRE_FALSE(csv.contains("GPUUtilization"));
	REQUIRE_FALSE(csv.contains("GPUPower"));
	REQUIRE_FALSE(csv.contains("42.00"));
}

TEST_CASE("FormatFrameCsv writes NA for missing telemetry under all-columns", "[unit][ci][isolated][reporting]")
{
	rpt::CaptureSegmentFramePackage framePackage{};
	framePackage.sessionStartNs = 0;
	framePackage.allFrameCsvColumns = true;
	AddMinimalExportCatalog_(framePackage);
	agg::FrameRecord frame{};
	frame.frameIndex = 0;
	frame.frameFields.emplace(msr::StreamId{1}, 0x1000ULL);
	framePackage.frameRecords = {frame};

	const std::string csv = rpt::FormatFrameCsv(framePackage);
	REQUIRE(csv.contains("GPUUtilization"));
	REQUIRE(csv.contains("GPUPower"));
	REQUIRE(csv.contains("0x1000,NA,NA"));
}
