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

TEST_CASE("frame csv exports CPU frequency in GHz and GPU memory in bytes", "[unit][ci][telemetry]")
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
		{.catalogId = "#vram_used_bytes",
		 .csvColumnName = "GPUMemUsed",
		 .exportOrdinal = 1400,
		 .delivery = msr::StreamDelivery::Event,
		 .streamId = msr::StreamId{2},
		 .valueFormat = pcom::fmt::kBytesExportInteger},
		{.catalogId = "#gpu_vram_total_bytes",
		 .csvColumnName = "GPUMemTotalSize",
		 .exportOrdinal = 1450,
		 .delivery = msr::StreamDelivery::Static,
		 .streamId = msr::StreamId{3},
		 .valueFormat = pcom::fmt::kBytesExportInteger},
		{.catalogId = "#gpu_mem_clock_mhz",
		 .csvColumnName = "VRAMFrequency",
		 .exportOrdinal = 1700,
		 .delivery = msr::StreamDelivery::Event,
		 .streamId = msr::StreamId{4},
		 .valueFormat = pcom::fmt::kFrequencyMegaHertz},
		{.catalogId = "#cpu_frequency_ghz",
		 .csvColumnName = "CPUFrequency",
		 .exportOrdinal = 1900,
		 .delivery = msr::StreamDelivery::Event,
		 .streamId = msr::StreamId{5},
		 .valueFormat = pcom::fmt::kFrequencyGigaHertz},
	};
	agg::FrameRecord frame{};
	frame.frameFields.emplace(msr::StreamId{1}, 0xABCULL);
	frame.associatedMetrics.emplace(msr::StreamId{2}, 2147483648.0);
	frame.associatedMetrics.emplace(msr::StreamId{3}, 8589934592.0);
	frame.associatedMetrics.emplace(msr::StreamId{4}, 1600.0);
	frame.associatedMetrics.emplace(msr::StreamId{5}, 3.450);
	framePackage.frameRecords = {frame};

	const std::string csv = rpt::FormatFrameCsv(framePackage);
	REQUIRE(csv.contains("GPUMemUsed"));
	REQUIRE(csv.contains("GPUMemTotalSize"));
	REQUIRE(csv.contains("VRAMFrequency"));
	REQUIRE(csv.contains("CPUFrequency"));
	REQUIRE(csv.contains("2147483648"));
	REQUIRE(csv.contains("8589934592"));
	REQUIRE(csv.contains("1600.0"));
	REQUIRE(csv.contains("3.450"));
	REQUIRE_FALSE(csv.contains("GPUMemorySizeUsed"));
	REQUIRE_FALSE(csv.contains("GPUMemoryTotal"));
	REQUIRE_FALSE(csv.contains("GPUMemoryFrequency"));
}

TEST_CASE("frame csv writes NA for missing telemetry samples on retained columns", "[unit][ci][telemetry]")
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
	agg::FrameRecord withSample{};
	withSample.frameFields.emplace(msr::StreamId{1}, 0x1000ULL);
	withSample.associatedMetrics.emplace(msr::StreamId{2}, 55.0);
	agg::FrameRecord missingSample{};
	missingSample.frameFields.emplace(msr::StreamId{1}, 0x2000ULL);
	framePackage.frameRecords = {withSample, missingSample};

	const std::string csv = rpt::FormatFrameCsv(framePackage);
	REQUIRE(csv.contains("GPUUtilization"));
	REQUIRE(csv.contains("55.00"));
	REQUIRE(csv.contains(",NA"));
}

TEST_CASE("frame csv omits never-sampled telemetry columns by default", "[unit][ci][telemetry]")
{
	rpt::CaptureSegmentFramePackage framePackage{};
	framePackage.sessionStartNs = 0;
	framePackage.allFrameCsvColumns = false;
	framePackage.frameExportCatalog = {
		{.catalogId = "#swapchain_handle",
		 .csvColumnName = "SwapChainAddress",
		 .exportOrdinal = 100,
		 .delivery = msr::StreamDelivery::Event,
		 .streamId = msr::StreamId{1},
		 .valueFormat = pcom::fmt::kHexHandle},
		{.catalogId = "#gpu_temp_c",
		 .csvColumnName = "GPUTemperature",
		 .exportOrdinal = 1300,
		 .delivery = msr::StreamDelivery::Event,
		 .streamId = msr::StreamId{2},
		 .valueFormat = pcom::fmt::kTempCelsius},
	};
	agg::FrameRecord frame{};
	frame.frameFields.emplace(msr::StreamId{1}, 0x1000ULL);
	framePackage.frameRecords = {frame};

	const std::string csv = rpt::FormatFrameCsv(framePackage);
	REQUIRE(csv.contains("SwapChainAddress"));
	REQUIRE_FALSE(csv.contains("GPUTemperature"));
}

TEST_CASE("frame csv keeps never-sampled columns as NA with all-columns", "[unit][ci][telemetry]")
{
	rpt::CaptureSegmentFramePackage framePackage{};
	framePackage.sessionStartNs = 0;
	framePackage.allFrameCsvColumns = true;
	framePackage.frameExportCatalog = {
		{.catalogId = "#swapchain_handle",
		 .csvColumnName = "SwapChainAddress",
		 .exportOrdinal = 100,
		 .delivery = msr::StreamDelivery::Event,
		 .streamId = msr::StreamId{1},
		 .valueFormat = pcom::fmt::kHexHandle},
		{.catalogId = "#gpu_temp_c",
		 .csvColumnName = "GPUTemperature",
		 .exportOrdinal = 1300,
		 .delivery = msr::StreamDelivery::Event,
		 .streamId = msr::StreamId{2},
		 .valueFormat = pcom::fmt::kTempCelsius},
	};
	agg::FrameRecord frame{};
	frame.frameFields.emplace(msr::StreamId{1}, 0x1000ULL);
	framePackage.frameRecords = {frame};

	const std::string csv = rpt::FormatFrameCsv(framePackage);
	REQUIRE(csv.contains("GPUTemperature"));
	REQUIRE(csv.contains("0x1000,NA"));
}
