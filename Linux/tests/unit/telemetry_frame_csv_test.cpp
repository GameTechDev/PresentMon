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

TEST_CASE("frame csv includes associated telemetry on frame rows", "[unit][ci][telemetry]")
{
	rpt::CaptureSegmentFramePackage framePackage{};
	framePackage.sessionStartNs = 0;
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
	};
	agg::FrameRecord frame{};
	frame.frameIndex = 0;
	frame.frameFields.emplace(msr::StreamId{1}, 42ULL);
	frame.associatedMetrics.emplace(msr::StreamId{2}, 77.0);
	framePackage.frameRecords = {frame};

	const std::string csv = rpt::FormatFrameCsv(framePackage);
	REQUIRE(csv.contains("SwapChainAddress"));
	REQUIRE(csv.contains("GPUUtilization"));
	REQUIRE(csv.find(",fps,") == std::string::npos);
	REQUIRE(csv.find("77.00") != std::string::npos);
	REQUIRE(csv.find("0x2A") != std::string::npos);
}
