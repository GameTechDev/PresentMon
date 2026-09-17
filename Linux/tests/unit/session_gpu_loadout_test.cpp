// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Measurement/StreamCatalog.h>
#include <Session/SessionActivation.h>
#include <Session/SessionLoadout.h>

#include <catch2/catch_test_macros.hpp>

#include <optional>
#include <span>
#include <string>
#include <vector>

namespace msr = pmon::lin::msr;
namespace ses = pmon::lin::ses;

namespace {
[[nodiscard]] msr::CatalogStreamEntry EventGpuLeaf(const std::string_view catalogId)
{
	return msr::CatalogStreamEntry{
		.catalogId = std::string(catalogId), .delivery = msr::StreamDelivery::Event, .streamId = msr::StreamId{1}};
}

[[nodiscard]] msr::StreamCatalog MakeGpuCatalog(const msr::LogicalDeviceId idA, const msr::LogicalDeviceId idB,
												const std::vector<msr::CatalogStreamEntry>& streamsA,
												const std::vector<msr::CatalogStreamEntry>& streamsB)
{
	msr::StreamCatalog catalog;
	catalog.devices.push_back(
		msr::DeviceStreamCatalog{.device = msr::LogicalDeviceDescriptor{.id = idA}, .streams = streamsA});
	catalog.devices.push_back(
		msr::DeviceStreamCatalog{.device = msr::LogicalDeviceDescriptor{.id = idB}, .streams = streamsB});
	return catalog;
}
} // namespace

TEST_CASE("PickSessionGpu prefers adapter with more loadout coverage", "[unit][ci][session]")
{
	msr::StreamCatalog loadoutCatalog;
	loadoutCatalog.global.push_back(EventGpuLeaf("#cpu_util_percent"));
	loadoutCatalog.global.push_back(EventGpuLeaf("#gpu_util_percent"));
	loadoutCatalog.global.push_back(EventGpuLeaf("#gpu_power_w"));
	const auto templateLoadout = ses::DefaultSessionLoadout(loadoutCatalog, false);
	const msr::LogicalDeviceId gpuA{1};
	const msr::LogicalDeviceId gpuB{2};
	const msr::StreamCatalog catalog = MakeGpuCatalog(
		gpuA, gpuB, {EventGpuLeaf("#gpu_util_percent")},
		{EventGpuLeaf("#gpu_util_percent"), EventGpuLeaf("#gpu_power_w"), EventGpuLeaf("#gpu_temp_celsius")});

	const auto picked = ses::PickSessionGpu(templateLoadout, catalog);
	REQUIRE(picked == gpuB);
}

TEST_CASE("ApplySessionGpuToLoadout scopes GPU catalog ids only", "[unit][ci][session]")
{
	const std::vector<ses::SessionLoadout::Entry> templateLoadout = {
		{.catalogId = "#cpu_util_percent", .periodNs = 100'000'000ULL, .logicalDeviceId = std::nullopt},
		{.catalogId = "#gpu_util_percent", .periodNs = 100'000'000ULL, .logicalDeviceId = std::nullopt},
	};
	const msr::LogicalDeviceId gpu{1};
	msr::StreamCatalog catalog;
	catalog.devices.push_back(msr::DeviceStreamCatalog{.device = msr::LogicalDeviceDescriptor{.id = gpu},
													   .streams = {EventGpuLeaf("#gpu_util_percent")}});

	const auto scoped = ses::ApplySessionGpuToLoadout(templateLoadout, catalog, gpu);
	REQUIRE(scoped.size() == 2);
	REQUIRE_FALSE(scoped[0].logicalDeviceId.has_value());
	REQUIRE(scoped[1].logicalDeviceId == gpu);
}
