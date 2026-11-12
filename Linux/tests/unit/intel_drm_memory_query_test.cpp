// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "IntelDrmMemoryQuery.h"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdint>
#include <limits>

namespace pcom = pmon::lin::pcom;

TEST_CASE("i915 DRM memory query sums device-local regions", "[unit][ci][telemetry][drm_memory]")
{
	std::array<drm_i915_memory_region_info, 3> regions{};
	regions[0].region.memory_class = I915_MEMORY_CLASS_SYSTEM;
	regions[0].probed_size = 32ULL * 1024 * 1024 * 1024;
	regions[1].region.memory_class = I915_MEMORY_CLASS_DEVICE;
	regions[1].probed_size = 4ULL * 1024 * 1024 * 1024;
	regions[2].region.memory_class = I915_MEMORY_CLASS_DEVICE;
	regions[2].probed_size = 4ULL * 1024 * 1024 * 1024;

	const auto totalBytes = pcom::SumI915DeviceMemoryBytes(regions);
	REQUIRE(totalBytes == 8ULL * 1024 * 1024 * 1024);
}

TEST_CASE("Xe DRM memory query sums VRAM regions", "[unit][ci][telemetry][drm_memory]")
{
	std::array<drm_xe_mem_region, 3> regions{};
	regions[0].mem_class = DRM_XE_MEM_REGION_CLASS_SYSMEM;
	regions[0].total_size = 64ULL * 1024 * 1024 * 1024;
	regions[1].mem_class = DRM_XE_MEM_REGION_CLASS_VRAM;
	regions[1].total_size = 6ULL * 1024 * 1024 * 1024;
	regions[2].mem_class = DRM_XE_MEM_REGION_CLASS_VRAM;
	regions[2].total_size = 2ULL * 1024 * 1024 * 1024;

	const auto totalBytes = pcom::SumXeDeviceMemoryBytes(regions);
	REQUIRE(totalBytes == 8ULL * 1024 * 1024 * 1024);
}

TEST_CASE("DRM memory query rejects absent device memory", "[unit][ci][telemetry][drm_memory]")
{
	std::array<drm_i915_memory_region_info, 1> i915Regions{};
	i915Regions[0].region.memory_class = I915_MEMORY_CLASS_SYSTEM;
	i915Regions[0].probed_size = 16ULL * 1024 * 1024 * 1024;
	std::array<drm_xe_mem_region, 1> xeRegions{};
	xeRegions[0].mem_class = DRM_XE_MEM_REGION_CLASS_SYSMEM;
	xeRegions[0].total_size = 16ULL * 1024 * 1024 * 1024;

	REQUIRE_THROWS_AS(pcom::SumI915DeviceMemoryBytes(i915Regions), pcom::IntelDrmMemoryQueryError);
	REQUIRE_THROWS_AS(pcom::SumXeDeviceMemoryBytes(xeRegions), pcom::IntelDrmMemoryQueryError);
}

TEST_CASE("DRM memory query rejects byte-count overflow", "[unit][ci][telemetry][drm_memory]")
{
	std::array<drm_i915_memory_region_info, 2> regions{};
	regions[0].region.memory_class = I915_MEMORY_CLASS_DEVICE;
	regions[0].probed_size = std::numeric_limits<std::uint64_t>::max();
	regions[1].region.memory_class = I915_MEMORY_CLASS_DEVICE;
	regions[1].probed_size = 1;

	REQUIRE_THROWS_AS(pcom::SumI915DeviceMemoryBytes(regions), pcom::IntelDrmMemoryQueryError);
}
