// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <drm/i915_drm.h>
#include <drm/xe_drm.h>

#include <cstdint>
#include <span>
#include <stdexcept>
#include <string>

namespace pmon::lin::pcom {
/// Classifies failures so the provider can choose discovery-time logging severity.
enum class IntelDrmMemoryQueryFailureKind
{
	SourceUnavailable,
	InvalidResponse,
	NoDeviceMemory,
	Overflow,
	UnsupportedDriver,
};

/// Carries the failed DRM query stage and classification to the provider logging boundary.
class IntelDrmMemoryQueryError final : public std::runtime_error
{
public:
	/// Creates a query failure with a complete diagnostic message.
	IntelDrmMemoryQueryError(IntelDrmMemoryQueryFailureKind kind, std::string message);

	/// Returns the failure category used to classify initial discovery failures.
	[[nodiscard]] IntelDrmMemoryQueryFailureKind GetKind() const noexcept { return kind_; }
private:
	/// Failure category independent of driver-specific message text.
	IntelDrmMemoryQueryFailureKind kind_;
};

/// Sums the probed bytes of i915 device-local memory regions; throws when none exist or the sum overflows.
[[nodiscard]] std::uint64_t SumI915DeviceMemoryBytes(std::span<const drm_i915_memory_region_info> regions);

/// Sums the usable bytes of Xe VRAM regions; throws when none exist or the sum overflows.
[[nodiscard]] std::uint64_t SumXeDeviceMemoryBytes(std::span<const drm_xe_mem_region> regions);

/// Queries an Intel DRM render node for total device-local memory; throws a classified failure on any unsuccessful
/// stage.
[[nodiscard]] std::uint64_t QueryIntelDrmDeviceMemoryBytes(const std::string& renderName,
														   const std::string& driverName);
} // namespace pmon::lin::pcom
