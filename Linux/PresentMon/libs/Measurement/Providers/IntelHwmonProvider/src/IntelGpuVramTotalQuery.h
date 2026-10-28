// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <cstdint>
#include <optional>
#include <string>

namespace pmon::lin::pcom {
/// Reads VRAM total bytes from PCI sysfs `mem_info_vram_total` when present.
[[nodiscard]] std::optional<uint64_t> ReadIntelGpuVramTotalSysfs(const std::string& sysfsPath);

/// Queries adapter VRAM total via DRM memory-region ioctls on the pci card node.
[[nodiscard]] std::optional<uint64_t> QueryIntelGpuVramTotalDrm(const std::string& pciBdf,
																const std::string& driverName);

/// Sysfs first, then DRM query fallback (i915 or xe).
[[nodiscard]] std::optional<uint64_t> ResolveIntelGpuVramTotalBytes(const std::string& pciBdf,
																	const std::string& driverName,
																	const std::string& sysfsPath);

/// Picks power cap sysfs micro-watts, falling back to hwmon max when cap is missing.
[[nodiscard]] std::optional<double> IntelGpuPowerLimitWattsFromMicroWatts(std::optional<uint64_t> capMicroWatts,
																		  std::optional<uint64_t> maxMicroWatts);
} // namespace pmon::lin::pcom
