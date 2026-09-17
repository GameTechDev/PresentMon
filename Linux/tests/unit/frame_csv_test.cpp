// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Aggregation/FrameRecord.h>
#include <Reporting/CaptureSegmentPackages.h>
#include <Reporting/FrameCsvWriter.h>

#include <Measurement/StreamValueFormat.h>
#include <StreamFormatPresets.h>

#include <catch2/catch_test_macros.hpp>

#include <string>

namespace agg = pmon::lin::agg;
namespace rpt = pmon::lin::rpt;
namespace msr = pmon::lin::msr;
namespace pcom = pmon::lin::pcom;

namespace {
inline constexpr msr::StreamValueFormat kSessionRelativeMillisecondsFloat_{
	.kind = msr::ValueKind::Float,
	.places = 3,
	.unit = msr::PhysicalUnit::Second,
	.exportScale = {.prefix = msr::ScalePrefix::Milli},
	.displayScale = {.prefix = msr::ScalePrefix::Milli},
	.sessionRelativeTime = true};

void AddPresentDerivedExportColumns_(rpt::CaptureSegmentFramePackage& framePackage)
{
	framePackage.frameExportCatalog.push_back({.catalogId = "#present_frame_index",
											   .csvColumnName = "FrameIndex",
											   .exportOrdinal = 700,
											   .delivery = msr::StreamDelivery::Event,
											   .streamId = msr::StreamId{10},
											   .valueFormat = pcom::fmt::kCountInteger});
	framePackage.frameExportCatalog.push_back({.catalogId = "#present_session_time_ms",
											   .csvColumnName = "TimeInMs",
											   .exportOrdinal = 800,
											   .delivery = msr::StreamDelivery::Event,
											   .streamId = msr::StreamId{11},
											   .valueFormat = kSessionRelativeMillisecondsFloat_});
	framePackage.frameExportCatalog.push_back({.catalogId = "#presented_frame_time",
											   .csvColumnName = "PresentedFrameTimeMs",
											   .exportOrdinal = 900,
											   .delivery = msr::StreamDelivery::Event,
											   .streamId = msr::StreamId{12},
											   .valueFormat = pcom::fmt::kMillisecondsFloat});
}

void AddMinimalFrameExportCatalog_(rpt::CaptureSegmentFramePackage& framePackage)
{
	framePackage.frameExportCatalog = {
		{.catalogId = "#swapchain_handle",
		 .csvColumnName = "SwapChainAddress",
		 .exportOrdinal = 100,
		 .delivery = msr::StreamDelivery::Event,
		 .streamId = msr::StreamId{1},
		 .valueFormat = pcom::fmt::kHexHandle},
		{.catalogId = "#workload_pid",
		 .csvColumnName = "ProcessId",
		 .exportOrdinal = 200,
		 .delivery = msr::StreamDelivery::Static,
		 .streamId = msr::StreamId{99},
		 .valueFormat = pcom::fmt::kOpaqueIdInteger},
		{.catalogId = "#gpu_device_name",
		 .csvColumnName = "GPUDeviceName",
		 .exportOrdinal = 600,
		 .delivery = msr::StreamDelivery::Static,
		 .streamId = msr::StreamId{2},
		 .valueFormat = pcom::fmt::kString},
	};
	AddPresentDerivedExportColumns_(framePackage);
}
} // namespace

TEST_CASE("frame csv lists monotonic presentation timestamps in order", "[unit][ci]")
{
	rpt::CaptureSegmentFramePackage framePackage{};
	framePackage.sessionStartNs = 0;
	AddMinimalFrameExportCatalog_(framePackage);
	agg::FrameRecord first{};
	first.frameAnchorTimeMs = 0.5;
	first.frameFields.emplace(msr::StreamId{1}, 0x1000ULL);
	first.frameFields.emplace(msr::StreamId{99}, static_cast<std::int32_t>(60586));
	first.associatedMetrics.emplace(msr::StreamId{10}, 0.0);
	first.associatedMetrics.emplace(msr::StreamId{11}, 0.5);
	first.associatedMetrics.emplace(msr::StreamId{12}, 0.0);
	agg::FrameRecord second{};
	second.frameAnchorTimeMs = 2.0;
	second.frameFields.emplace(msr::StreamId{1}, 0x2000ULL);
	second.associatedMetrics.emplace(msr::StreamId{10}, 1.0);
	second.associatedMetrics.emplace(msr::StreamId{11}, 2.0);
	second.associatedMetrics.emplace(msr::StreamId{12}, 1.5);
	framePackage.frameRecords = {first, second};

	const std::string csv = rpt::FormatFrameCsv(framePackage);
	REQUIRE(csv.contains("SwapChainAddress"));
	REQUIRE(csv.contains("FrameIndex"));
	REQUIRE(csv.contains("0x1000"));
	REQUIRE(csv.contains("0x1000,60586,"));
	REQUIRE_FALSE(csv.contains("0x1000,ECAA"));
	REQUIRE(csv.contains("0x2000"));
	REQUIRE(csv.contains("1.500"));
}

TEST_CASE("frame csv normalizes timestamps to capture session start", "[unit][ci]")
{
	rpt::CaptureSegmentFramePackage framePackage{};
	framePackage.sessionStartNs = 5'000'000'000ULL;
	AddMinimalFrameExportCatalog_(framePackage);
	agg::FrameRecord first{};
	first.frameAnchorTimeMs = 6000.0;
	first.associatedMetrics.emplace(msr::StreamId{10}, 0.0);
	first.associatedMetrics.emplace(msr::StreamId{11}, 6000.0);
	first.associatedMetrics.emplace(msr::StreamId{12}, 0.0);
	agg::FrameRecord second{};
	second.frameAnchorTimeMs = 7500.0;
	second.associatedMetrics.emplace(msr::StreamId{10}, 1.0);
	second.associatedMetrics.emplace(msr::StreamId{11}, 7500.0);
	second.associatedMetrics.emplace(msr::StreamId{12}, 1500.0);
	framePackage.frameRecords = {first, second};

	const std::string csv = rpt::FormatFrameCsv(framePackage);
	REQUIRE(csv.contains("1000.000"));
	REQUIRE(csv.contains("2500.000"));
	REQUIRE(csv.contains("1500.000"));
}

TEST_CASE("frame csv includes session GPU device name column", "[unit][ci]")
{
	rpt::CaptureSegmentFramePackage framePackage{};
	framePackage.sessionStartNs = 0;
	AddMinimalFrameExportCatalog_(framePackage);
	agg::FrameRecord frame{};
	frame.frameAnchorTimeMs = 1.0;
	frame.frameFields.emplace(msr::StreamId{1}, 0x1000ULL);
	frame.associatedMetrics.emplace(msr::StreamId{10}, 0.0);
	frame.associatedMetrics.emplace(msr::StreamId{11}, 1.0);
	frame.associatedMetrics.emplace(msr::StreamId{12}, 0.0);
	frame.associatedMetrics.emplace(msr::StreamId{2}, std::string{"Intel Arc Graphics"});
	framePackage.frameRecords = {frame};

	const std::string csv = rpt::FormatFrameCsv(framePackage);
	REQUIRE(csv.contains("GPUDeviceName"));
	REQUIRE(csv.contains("Intel Arc Graphics"));
}

TEST_CASE("frame csv is omitted when capture failed", "[unit][ci]")
{
	rpt::CaptureSegmentFramePackage framePackage{};
	framePackage.errorMessage = "fork failed";

	REQUIRE(rpt::FormatFrameCsv(framePackage).empty());
}
