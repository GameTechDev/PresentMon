// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "StreamPollPresets.h"

#include <Measurement/StreamAggregationBinding.h>
#include <Session/SessionActivation.h>
#include <Session/SessionLoadout.h>

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <optional>
#include <span>

namespace msr = pmon::lin::msr;
namespace ses = pmon::lin::ses;
namespace pcom = pmon::lin::pcom;

namespace {
[[nodiscard]] bool LoadoutContains(const std::span<const ses::SessionLoadout::Entry> loadout, const char* id)
{
	for (const ses::SessionLoadout::Entry& entry : loadout) {
		if (entry.catalogId == id) {
			return true;
		}
	}
	return false;
}

[[nodiscard]] std::optional<uint64_t> LoadoutPeriodNs(const std::span<const ses::SessionLoadout::Entry> loadout,
													  const char* id)
{
	for (const ses::SessionLoadout::Entry& entry : loadout) {
		if (entry.catalogId == id) {
			return entry.periodNs;
		}
	}
	return std::nullopt;
}

[[nodiscard]] msr::StreamCatalog SyntheticDefaultLoadoutCatalog()
{
	msr::StreamCatalog catalog;
	catalog.global.push_back(msr::CatalogStreamEntry{
		.catalogId = "#cpu_util_percent",
		.csvColumnName = "CPUUtilization",
		.exportOrdinal = 1800,
		.visibility = msr::StreamVisibility::Public,
		.delivery = msr::StreamDelivery::Event,
		.streamId = msr::StreamId{1},
		.pollSchedule = pcom::poll::kPolledTelemetry,
		.aggregationBinding = msr::aggb::kSegmentDefault,
	});
	catalog.global.push_back(msr::CatalogStreamEntry{
		.catalogId = "#gpu_core_clock_max_mhz",
		.csvColumnName = "GPUCoreClockMax",
		.exportOrdinal = 500,
		.visibility = msr::StreamVisibility::Private,
		.delivery = msr::StreamDelivery::Static,
		.streamId = msr::StreamId{2},
	});
	catalog.global.push_back(msr::CatalogStreamEntry{
		.catalogId = "#present_end_ms",
		.csvColumnName = "PresentEndMs",
		.exportOrdinal = 100,
		.visibility = msr::StreamVisibility::Private,
		.delivery = msr::StreamDelivery::Event,
		.streamId = msr::StreamId{3},
		.aggregationBinding = msr::aggb::kFrameEssential,
	});
	return catalog;
}
} // namespace

TEST_CASE("Default session loadout follows catalog export policy on synthetic catalog", "[unit][ci][session]")
{
	const msr::StreamCatalog catalog = SyntheticDefaultLoadoutCatalog();
	const auto loadout = ses::DefaultSessionLoadout(catalog);
	REQUIRE_FALSE(loadout.empty());
	REQUIRE(LoadoutContains(loadout, "#cpu_util_percent"));
	REQUIRE_FALSE(LoadoutContains(loadout, "#gpu_core_clock_max_mhz"));

	const auto telemetryOnly = ses::DefaultSessionLoadout(catalog, false);
	REQUIRE_FALSE(LoadoutContains(telemetryOnly, "#present_end_ms"));
	REQUIRE_FALSE(LoadoutContains(loadout, "#present_end_ms"));

	REQUIRE(LoadoutPeriodNs(loadout, "#cpu_util_percent").has_value());
	REQUIRE(*LoadoutPeriodNs(loadout, "#cpu_util_percent") == 100'000'000ULL);
}
