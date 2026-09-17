// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "DeviceFingerprint.h"

#include <catch2/catch_test_macros.hpp>

namespace msr = pmon::lin::msr;

TEST_CASE("DeviceFingerprint graphics adapter stores pci bdf", "[unit][ci][measurement]")
{
	const msr::DeviceFingerprint fp = msr::DeviceFingerprint::GraphicsAdapter("0000:03:00.0", "Intel GPU");
	REQUIRE(fp.pciBdf.has_value());
	REQUIRE(*fp.pciBdf == "0000:03:00.0");
	REQUIRE(fp.deviceName == "Intel GPU");
}
