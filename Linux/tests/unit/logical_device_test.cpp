// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "DeviceFingerprint.h"
#include "Measurement/StreamEvent.h"
#include "StreamRegistry.h"
#include "StreamResolveKey.h"
#include <Measurement/StreamCatalog.h>
#include <catch2/catch_test_macros.hpp>
#include <optional>
#include <unistd.h>

namespace msr = pmon::lin::msr;

TEST_CASE("DeviceFingerprint merge matches graphics adapter by pci bdf", "[unit][ci][measurement]")
{
	const msr::DeviceFingerprint a = msr::DeviceFingerprint::GraphicsAdapter("0000:03:00.0", "GPU A");
	const msr::DeviceFingerprint b = msr::DeviceFingerprint::GraphicsAdapter("0000:03:00.0", "GPU B");
	REQUIRE(msr::FingerprintsMerge(a, b));
	REQUIRE_FALSE(msr::FingerprintsMerge(a, msr::DeviceFingerprint::GraphicsAdapter("0000:04:00.0")));
}

TEST_CASE("ReadPciDeviceDisplayName prefers lspci over sysfs device id token", "[unit][measurement]")
{
	const std::string name = msr::ReadPciDeviceDisplayName("0000:67:00.0");
	if (access("/sys/bus/pci/devices/0000:67:00.0/device", F_OK) != 0) {
		SKIP("PCI device 0000:67:00.0 not present on this recorder");
	}
	REQUIRE_FALSE(name.empty());
	REQUIRE(name != "0x56a1");
	REQUIRE(name.find("Intel") != std::string::npos);
}

TEST_CASE("StreamRegistry resolves present metrics without logical device", "[unit][ci][measurement]")
{
	msr::StreamRegistry registry;
	const msr::StreamId streamId{1};
	registry.AddResolved({.streamId = streamId,
						  .catalogId = "#present_end_ms",
						  .logicalDeviceId = std::nullopt,
						  .streamBinding = msr::StreamBindingRequirement::WorkloadPid});

	const msr::StreamResolveKey key{.catalogId = "#present_end_ms"};
	const auto resolved = registry.FindStreamId(key);
	REQUIRE(resolved.has_value());
	REQUIRE(*resolved == streamId);
	const auto entry = registry.FindByStreamId(*resolved);
	REQUIRE(entry.has_value());
	REQUIRE_FALSE(entry->logicalDeviceId.has_value());
	REQUIRE(entry->streamBinding == msr::StreamBindingRequirement::WorkloadPid);
}
