// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Aggregation/FrameRecord.h>
#include <Reporting/CaptureSegmentPackages.h>
#include <Reporting/FrameCsvWriter.h>

#include <StreamFormatPresets.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstddef>
#include <string>

namespace agg = pmon::lin::agg;
namespace rpt = pmon::lin::rpt;
namespace msr = pmon::lin::msr;
namespace pcom = pmon::lin::pcom;

namespace {
void AddPresentDerivedExportColumns_(rpt::CaptureSegmentFramePackage& framePackage)
{
	framePackage.frameExportCatalog.push_back({.catalogId = "#present_frame_index",
											   .csvColumnName = "FrameIndex",
											   .exportOrdinal = 700,
											   .delivery = msr::StreamDelivery::Event,
											   .streamId = msr::StreamId{10},
											   .valueFormat = pcom::fmt::kCountInteger});
	framePackage.frameExportCatalog.push_back({.catalogId = "#present_session_time_ms",
											   .csvColumnName = "TimeInSeconds",
											   .exportOrdinal = 800,
											   .delivery = msr::StreamDelivery::Event,
											   .streamId = msr::StreamId{11},
											   .valueFormat = pcom::fmt::kSessionRelativeSecondsFloat});
	framePackage.frameExportCatalog.push_back({.catalogId = "#presented_frame_time",
											   .csvColumnName = "msBetweenPresents",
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
		 .csvColumnName = "ProcessID",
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

TEST_CASE("frame csv uses Windows-compatible present headers", "[unit][ci]")
{
	rpt::CaptureSegmentFramePackage framePackage{};
	framePackage.sessionStartNs = 0;
	AddMinimalFrameExportCatalog_(framePackage);
	agg::FrameRecord frame{};
	frame.frameFields.emplace(msr::StreamId{1}, 0x1000ULL);
	frame.associatedMetrics.emplace(msr::StreamId{99}, (std::int32_t)60586);
	frame.associatedMetrics.emplace(msr::StreamId{10}, 1.0);
	frame.associatedMetrics.emplace(msr::StreamId{11}, 16.667);
	frame.associatedMetrics.emplace(msr::StreamId{12}, 16.667);
	framePackage.frameRecords = {frame};

	const std::string csv = rpt::FormatFrameCsv(framePackage);
	REQUIRE(csv.contains("ProcessID"));
	REQUIRE(csv.contains("TimeInSeconds"));
	REQUIRE(csv.contains("msBetweenPresents"));
	REQUIRE_FALSE(csv.contains("ProcessId"));
	REQUIRE_FALSE(csv.contains("TimeInMs"));
	REQUIRE_FALSE(csv.contains("PresentedFrameTimeMs"));
}

TEST_CASE("frame csv lists monotonic presentation timestamps in order", "[unit][ci]")
{
	rpt::CaptureSegmentFramePackage framePackage{};
	framePackage.sessionStartNs = 0;
	AddMinimalFrameExportCatalog_(framePackage);
	agg::FrameRecord first{};
	first.frameAnchorTimeMs = 0.5;
	first.frameFields.emplace(msr::StreamId{1}, 0x1000ULL);
	first.associatedMetrics.emplace(msr::StreamId{99}, (std::int32_t)60586);
	first.associatedMetrics.emplace(msr::StreamId{10}, 0.0);
	first.associatedMetrics.emplace(msr::StreamId{11}, 0.5);
	// No msBetweenPresents: first present on a swap chain is omitted from CSV.
	agg::FrameRecord second{};
	second.frameAnchorTimeMs = 2.0;
	second.frameFields.emplace(msr::StreamId{1}, 0x2000ULL);
	second.associatedMetrics.emplace(msr::StreamId{99}, (std::int32_t)60586);
	second.associatedMetrics.emplace(msr::StreamId{10}, 1.0);
	second.associatedMetrics.emplace(msr::StreamId{11}, 2.0);
	second.associatedMetrics.emplace(msr::StreamId{12}, 1.5);
	framePackage.frameRecords = {first, second};

	const std::string csv = rpt::FormatFrameCsv(framePackage);
	REQUIRE(csv.contains("SwapChainAddress"));
	REQUIRE(csv.contains("FrameIndex"));
	REQUIRE_FALSE(csv.contains("0x1000"));
	REQUIRE(csv.contains("0x2000"));
	REQUIRE(csv.contains("1.500"));
}

TEST_CASE("frame csv exports session-relative time in seconds", "[unit][ci]")
{
	rpt::CaptureSegmentFramePackage framePackage{};
	framePackage.sessionStartNs = 5'000'000'000ULL;
	AddMinimalFrameExportCatalog_(framePackage);
	agg::FrameRecord first{};
	first.frameAnchorTimeMs = 6000.0;
	first.associatedMetrics.emplace(msr::StreamId{10}, 0.0);
	first.associatedMetrics.emplace(msr::StreamId{11}, 6000.0);
	agg::FrameRecord second{};
	second.frameAnchorTimeMs = 7500.0;
	second.associatedMetrics.emplace(msr::StreamId{10}, 1.0);
	second.associatedMetrics.emplace(msr::StreamId{11}, 7500.0);
	second.associatedMetrics.emplace(msr::StreamId{12}, 1500.0);
	framePackage.frameRecords = {first, second};

	const std::string csv = rpt::FormatFrameCsv(framePackage);
	REQUIRE(csv.contains("2.500000"));
	REQUIRE(csv.contains("1500.000"));
	REQUIRE_FALSE(csv.contains("2500.000"));
	REQUIRE_FALSE(csv.contains("1000.000"));
}

TEST_CASE("frame csv omits first present row without inventing an interval", "[unit][ci]")
{
	rpt::CaptureSegmentFramePackage framePackage{};
	framePackage.sessionStartNs = 0;
	AddMinimalFrameExportCatalog_(framePackage);
	agg::FrameRecord first{};
	first.frameFields.emplace(msr::StreamId{1}, 0x1000ULL);
	first.associatedMetrics.emplace(msr::StreamId{10}, 0.0);
	first.associatedMetrics.emplace(msr::StreamId{11}, 1.0);
	agg::FrameRecord second{};
	second.frameFields.emplace(msr::StreamId{1}, 0x1000ULL);
	second.associatedMetrics.emplace(msr::StreamId{10}, 1.0);
	second.associatedMetrics.emplace(msr::StreamId{11}, 17.0);
	second.associatedMetrics.emplace(msr::StreamId{12}, 16.0);
	framePackage.frameRecords = {first, second};

	const std::string csv = rpt::FormatFrameCsv(framePackage);
	const auto headerEnd = csv.find('\n');
	REQUIRE(headerEnd != std::string::npos);
	const std::string body = csv.substr(headerEnd + 1);
	REQUIRE(body.find('\n') != std::string::npos);
	REQUIRE(std::count(body.begin(), body.end(), '\n') == 1);
	REQUIRE(csv.contains("16.000"));
}

TEST_CASE("frame csv keeps every record when the first recorded frame already has an interval", "[unit][ci]")
{
	// A swap chain whose first present landed before the recording window: the first recorded frame
	// carries a between-presents interval, so no row is omitted and the CSV row count equals the
	// recorded frame count (the summary frame count).
	rpt::CaptureSegmentFramePackage framePackage{};
	framePackage.sessionStartNs = 0;
	AddMinimalFrameExportCatalog_(framePackage);
	agg::FrameRecord first{};
	first.frameFields.emplace(msr::StreamId{1}, 0x1000ULL);
	first.associatedMetrics.emplace(msr::StreamId{10}, 2.0);
	first.associatedMetrics.emplace(msr::StreamId{11}, 3.0);
	first.associatedMetrics.emplace(msr::StreamId{12}, 16.0);
	agg::FrameRecord second{};
	second.frameFields.emplace(msr::StreamId{1}, 0x1000ULL);
	second.associatedMetrics.emplace(msr::StreamId{10}, 3.0);
	second.associatedMetrics.emplace(msr::StreamId{11}, 19.0);
	second.associatedMetrics.emplace(msr::StreamId{12}, 16.0);
	framePackage.frameRecords = {first, second};

	const std::string csv = rpt::FormatFrameCsv(framePackage);
	const auto headerEnd = csv.find('\n');
	REQUIRE(headerEnd != std::string::npos);
	const std::string body = csv.substr(headerEnd + 1);
	REQUIRE(std::count(body.begin(), body.end(), '\n') == 2);
	REQUIRE_FALSE(csv.contains(",NA\n"));
}

TEST_CASE("frame csv keeps first present row when requested", "[unit][ci]")
{
	rpt::CaptureSegmentFramePackage framePackage{};
	framePackage.sessionStartNs = 0;
	framePackage.keepFirstFrame = true;
	AddMinimalFrameExportCatalog_(framePackage);
	agg::FrameRecord first{};
	first.frameFields.emplace(msr::StreamId{1}, 0x1000ULL);
	first.associatedMetrics.emplace(msr::StreamId{10}, 0.0);
	first.associatedMetrics.emplace(msr::StreamId{11}, 1.0);
	agg::FrameRecord second{};
	second.frameFields.emplace(msr::StreamId{1}, 0x1000ULL);
	second.associatedMetrics.emplace(msr::StreamId{10}, 1.0);
	second.associatedMetrics.emplace(msr::StreamId{11}, 17.0);
	second.associatedMetrics.emplace(msr::StreamId{12}, 16.0);
	framePackage.frameRecords = {first, second};

	const std::string csv = rpt::FormatFrameCsv(framePackage);
	const auto headerEnd = csv.find('\n');
	REQUIRE(headerEnd != std::string::npos);
	const std::string body = csv.substr(headerEnd + 1);
	REQUIRE(std::count(body.begin(), body.end(), '\n') == 2);
	REQUIRE(csv.contains("0x1000"));
	REQUIRE(csv.contains(",NA\n"));
	REQUIRE(csv.contains("16.000"));
}

TEST_CASE("frame csv row count equals the data rows the csv writes", "[unit][ci]")
{
	rpt::CaptureSegmentFramePackage framePackage{};
	framePackage.sessionStartNs = 0;
	AddMinimalFrameExportCatalog_(framePackage);
	agg::FrameRecord first{};
	first.frameFields.emplace(msr::StreamId{1}, 0x1000ULL);
	first.associatedMetrics.emplace(msr::StreamId{10}, 0.0);
	first.associatedMetrics.emplace(msr::StreamId{11}, 1.0);
	agg::FrameRecord second{};
	second.frameFields.emplace(msr::StreamId{1}, 0x1000ULL);
	second.associatedMetrics.emplace(msr::StreamId{10}, 1.0);
	second.associatedMetrics.emplace(msr::StreamId{11}, 17.0);
	second.associatedMetrics.emplace(msr::StreamId{12}, 16.0);
	framePackage.frameRecords = {first, second};

	const auto dataRows = [](const std::string& csv) {
		const auto headerEnd = csv.find('\n');
		return (std::size_t)std::count(csv.begin() + (std::ptrdiff_t)headerEnd + 1, csv.end(), '\n');
	};
	REQUIRE(rpt::CountFrameCsvRows(framePackage) == 1);
	REQUIRE(dataRows(rpt::FormatFrameCsv(framePackage)) == 1);

	framePackage.keepFirstFrame = true;
	REQUIRE(rpt::CountFrameCsvRows(framePackage) == 2);
	REQUIRE(dataRows(rpt::FormatFrameCsv(framePackage)) == 2);

	framePackage.keepFirstFrame = false;
	framePackage.errorMessage = "fork failed";
	REQUIRE(rpt::CountFrameCsvRows(framePackage) == 0);
	REQUIRE(rpt::FormatFrameCsv(framePackage).empty());
}

TEST_CASE("frame csv includes session GPU device name column", "[unit][ci]")
{
	rpt::CaptureSegmentFramePackage framePackage{};
	framePackage.sessionStartNs = 0;
	AddMinimalFrameExportCatalog_(framePackage);
	agg::FrameRecord frame{};
	frame.frameAnchorTimeMs = 1.0;
	frame.frameFields.emplace(msr::StreamId{1}, 0x1000ULL);
	frame.associatedMetrics.emplace(msr::StreamId{10}, 1.0);
	frame.associatedMetrics.emplace(msr::StreamId{11}, 1.0);
	frame.associatedMetrics.emplace(msr::StreamId{12}, 16.0);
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
