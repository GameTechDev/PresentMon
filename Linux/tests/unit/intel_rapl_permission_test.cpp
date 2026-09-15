// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "IntelRaplPermission.h"
#include "IntelRaplGather.h"

#include <catch2/catch_test_macros.hpp>

namespace pcom = pmon::lin::pcom;

TEST_CASE("rapl permission hint is empty when process can read package energy", "[unit][telemetry][rapl]")
{
	if (!pcom::DiscoverIntelRaplPackageEnergyPath()) {
		SKIP("Intel RAPL package energy_uj not readable in this environment");
	}
	REQUIRE_FALSE(pcom::IntelRaplPermissionHintForProcess().has_value());
}
