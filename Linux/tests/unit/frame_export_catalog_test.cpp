// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "IStreamProvider.h"

#include <Measurement/StreamCatalog.h>
#include <Measurement/StreamCoordinator.h>
#include <Session/SessionActivation.h>
#include <Session/SessionLoadout.h>

#include <catch2/catch_test_macros.hpp>

#include <set>
#include <vector>

namespace msr = pmon::lin::msr;
namespace ses = pmon::lin::ses;

namespace {
[[nodiscard]] msr::StreamCoordinator EmptyCoordinatorForFrameExport()
{
	return msr::StreamCoordinator(std::vector<std::unique_ptr<msr::IStreamProvider>>{});
}
[[nodiscard]] msr::CatalogStreamEntry GpuUtilLeaf(const msr::StreamId streamId)
{
	return msr::CatalogStreamEntry{.catalogId = "#gpu_util_percent",
								   .csvColumnName = "GPUUtilization",
								   .exportOrdinal = 1000,
								   .delivery = msr::StreamDelivery::Event,
								   .streamId = streamId};
}

[[nodiscard]] msr::StreamCatalog TwoGpuCatalog(const msr::LogicalDeviceId idA, const msr::LogicalDeviceId idB,
											   const msr::StreamId streamA, const msr::StreamId streamB)
{
	msr::StreamCatalog catalog;
	catalog.devices.push_back(msr::DeviceStreamCatalog{
		.device = msr::LogicalDeviceDescriptor{.id = idA, .name = "GPU_A"}, .streams = {GpuUtilLeaf(streamA)}});
	catalog.devices.push_back(msr::DeviceStreamCatalog{
		.device = msr::LogicalDeviceDescriptor{.id = idB, .name = "GPU_B"}, .streams = {GpuUtilLeaf(streamB)}});
	return catalog;
}
} // namespace

TEST_CASE("BuildFrameExportColumns emits one column per subscribed stream id", "[unit][ci][session]")
{
	const msr::LogicalDeviceId gpuA{1};
	const msr::LogicalDeviceId gpuB{2};
	const msr::StreamCatalog catalog = TwoGpuCatalog(gpuA, gpuB, msr::StreamId{10}, msr::StreamId{11});
	const std::vector<ses::SessionLoadout::Entry> loadout = {
		{.catalogId = "#gpu_util_percent", .logicalDeviceId = gpuA},
		{.catalogId = "#gpu_util_percent", .logicalDeviceId = gpuB},
	};
	const msr::StreamCoordinator coordinator = EmptyCoordinatorForFrameExport();

	const std::vector<ses::SessionLoadout::FrameExportColumn> exportColumns =
		ses::BuildFrameExportColumns(catalog, loadout, std::nullopt, coordinator);
	REQUIRE(exportColumns.size() == 2);
	std::set<std::uint32_t> streamValues;
	for (const ses::SessionLoadout::FrameExportColumn& column : exportColumns) {
		REQUIRE(column.leaf.streamId.has_value());
		streamValues.insert(column.leaf.streamId->value);
	}
	REQUIRE(streamValues == std::set<std::uint32_t>{10, 11});
}

TEST_CASE("BuildFrameExportColumns default omits static columns without queryable values", "[unit][ci][session]")
{
	msr::StreamCatalog catalog;
	catalog.global.push_back({.catalogId = "#steam_app_id",
							  .csvColumnName = "SteamAppId",
							  .exportOrdinal = 400,
							  .delivery = msr::StreamDelivery::Static,
							  .streamId = msr::StreamId{40}});
	const std::vector<ses::SessionLoadout::Entry> loadout{};
	const msr::StreamCoordinator coordinator = EmptyCoordinatorForFrameExport();

	const auto defaultExport = ses::BuildFrameExportColumns(catalog, loadout, std::nullopt, coordinator, false);
	for (const ses::SessionLoadout::FrameExportColumn& column : defaultExport) {
		REQUIRE(column.leaf.catalogId != "#steam_app_id");
	}
}

TEST_CASE("BuildFrameExportColumns all public includes unavailable streams", "[unit][ci][session]")
{
	const msr::LogicalDeviceId gpu{1};
	msr::StreamCatalog catalog;
	catalog.devices.push_back(msr::DeviceStreamCatalog{
		.device = msr::LogicalDeviceDescriptor{.id = gpu},
		.streams = {GpuUtilLeaf(msr::StreamId{10}), msr::CatalogStreamEntry{.catalogId = "#gpu_mem_clock_mhz",
																			.csvColumnName = "GPUMemoryFrequency",
																			.exportOrdinal = 1700,
																			.delivery = msr::StreamDelivery::Event}}});
	const std::vector<ses::SessionLoadout::Entry> loadout = {
		{.catalogId = "#gpu_util_percent", .logicalDeviceId = gpu},
	};
	const msr::StreamCoordinator coordinator = EmptyCoordinatorForFrameExport();

	const std::vector<ses::SessionLoadout::FrameExportColumn> defaultExport =
		ses::BuildFrameExportColumns(catalog, loadout, gpu, coordinator, false);
	REQUIRE(defaultExport.size() == 1);
	REQUIRE(defaultExport.front().leaf.catalogId == "#gpu_util_percent");

	const std::vector<ses::SessionLoadout::FrameExportColumn> allExport =
		ses::BuildFrameExportColumns(catalog, loadout, gpu, coordinator, true);
	REQUIRE(allExport.size() == 2);
	bool sawUnavailable = false;
	for (const ses::SessionLoadout::FrameExportColumn& column : allExport) {
		if (column.leaf.catalogId == "#gpu_mem_clock_mhz") {
			sawUnavailable = true;
			REQUIRE_FALSE(column.leaf.streamId.has_value());
		}
	}
	REQUIRE(sawUnavailable);
}

TEST_CASE("BuildFrameExportColumns disambiguates duplicate csv column names", "[unit][ci][session]")
{
	const msr::LogicalDeviceId gpuA{1};
	const msr::LogicalDeviceId gpuB{2};
	const msr::StreamCatalog catalog = TwoGpuCatalog(gpuA, gpuB, msr::StreamId{10}, msr::StreamId{11});
	const std::vector<ses::SessionLoadout::Entry> loadout = {
		{.catalogId = "#gpu_util_percent", .logicalDeviceId = gpuA},
		{.catalogId = "#gpu_util_percent", .logicalDeviceId = gpuB},
	};
	const msr::StreamCoordinator coordinator = EmptyCoordinatorForFrameExport();

	const std::vector<ses::SessionLoadout::FrameExportColumn> exportColumns =
		ses::BuildFrameExportColumns(catalog, loadout, std::nullopt, coordinator);
	REQUIRE(exportColumns.size() == 2);
	std::size_t plainHeaders = 0;
	std::size_t suffixedHeaders = 0;
	for (const ses::SessionLoadout::FrameExportColumn& column : exportColumns) {
		if (column.leaf.csvColumnName == "GPUUtilization") {
			++plainHeaders;
		}
		if (column.leaf.csvColumnName == "GPUUtilization_GPU_B") {
			++suffixedHeaders;
		}
	}
	REQUIRE(plainHeaders == 1);
	REQUIRE(suffixedHeaders == 1);
}
