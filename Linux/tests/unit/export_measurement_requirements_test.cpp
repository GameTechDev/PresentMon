// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Session/SessionLoadout.h>
#include <Session/SessionActivation.h>
#include <Measurement/StreamCoordinator.h>

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <optional>
#include <span>

namespace ses = pmon::lin::ses;
namespace msr = pmon::lin::msr;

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

[[nodiscard]] msr::StreamCatalog ResolvedCoreCatalog()
{
	const auto coordinator = msr::StreamCoordinator::CreateWithCoreProviders();
	return coordinator->GetStreamCatalog();
}
} // namespace

TEST_CASE("Default session loadout follows catalog export policy", "[unit][measurement]")
{
	const msr::StreamCatalog catalog = ResolvedCoreCatalog();
	const auto loadout = ses::DefaultSessionLoadout(catalog);
	REQUIRE_FALSE(loadout.empty());
	REQUIRE(LoadoutContains(loadout, "#cpu_util_percent"));
	REQUIRE_FALSE(LoadoutContains(loadout, "#gpu_core_clock_max_mhz"));
	REQUIRE_FALSE(LoadoutContains(loadout, "#gpu_mem_clock_max_mhz"));

	const auto telemetryOnly = ses::DefaultSessionLoadout(catalog, false);
	REQUIRE_FALSE(LoadoutContains(telemetryOnly, "#present_end_ms"));
	REQUIRE_FALSE(LoadoutContains(telemetryOnly, "#present_start_ms"));
	REQUIRE_FALSE(LoadoutContains(loadout, "#present_start_ms"));
	REQUIRE_FALSE(LoadoutContains(loadout, "#present_end_ms"));
	REQUIRE_FALSE(LoadoutContains(telemetryOnly, "#swapchain_handle"));

	if (LoadoutContains(loadout, "#cpu_util_percent")) {
		REQUIRE(LoadoutPeriodNs(loadout, "#cpu_util_percent").has_value());
		REQUIRE(*LoadoutPeriodNs(loadout, "#cpu_util_percent") == 100'000'000ULL);
	}
	if (LoadoutContains(loadout, "#present_end_ms")) {
		REQUIRE_FALSE(LoadoutPeriodNs(loadout, "#present_end_ms").has_value());
	}
}
