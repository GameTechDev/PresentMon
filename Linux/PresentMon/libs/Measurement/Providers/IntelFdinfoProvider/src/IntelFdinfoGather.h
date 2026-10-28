// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace pmon::lin::pcom {
/// Rescan every 10 seconds for DRM descriptors opened after capture starts.
inline constexpr uint64_t kIntelFdinfoRediscoverPeriodNs = 10'000'000'000ULL;

/// Returns true when workload fdinfo paths should be rescanned for late-opened DRM fds.
[[nodiscard]] constexpr bool ShouldRediscoverIntelFdinfoPaths(const uint64_t nowNs, const uint64_t lastDiscoverNs,
															  const uint64_t periodNs = kIntelFdinfoRediscoverPeriodNs)
{
	if (lastDiscoverNs == 0) {
		return false;
	}
	return nowNs > lastDiscoverNs && (nowNs - lastDiscoverNs) >= periodNs;
}

/// Parsed Intel GPU telemetry from one fdinfo file (map key is PCI BDF).
struct IntelFdinfoGpuState
{
	/// Cumulative engine active time in nanoseconds (fdinfo field).
	uint64_t engineNs = 0;
	/// VRAM usage in bytes from fdinfo mem segment fields.
	uint64_t vramBytes = 0;
};

/// Per-client RCS cycle counters from a single fdinfo file (xe utilization).
struct IntelFdinfoClientRcs
{
	/// drm-client-id from fdinfo.
	std::string clientId;
	/// PCI BDF for the GPU (drm-pdev).
	std::string pciBdf;
	/// drm-cycles-rcs value.
	uint64_t cycles = 0;
	/// drm-total-cycles-rcs value.
	uint64_t totalCycles = 0;
};

/// Lists fdinfo paths whose drm-driver matches \p driverName (i915 or xe).
[[nodiscard]] std::vector<std::string> DiscoverIntelFdinfoPathsForDriver(int workloadPid, const std::string& procRoot,
																		 const std::string& driverName);

/// Reads drm-pdev from an fdinfo file header; empty when missing or unreadable.
[[nodiscard]] std::optional<std::string> ReadIntelFdinfoPciBdf(const std::string& path);

/// Merges one fdinfo file body into \p byBdf keyed by PCI BDF.
void MergeIntelFdinfoText(const std::string& text, std::map<std::string, IntelFdinfoGpuState>& byBdf);

/// Parses fdinfo files and merges GPU state keyed by PCI BDF.
[[nodiscard]] std::map<std::string, IntelFdinfoGpuState> GatherIntelFdinfoFromPaths(
	const std::vector<std::string>& paths);

/// Parses RCS cycle counters per fdinfo client (one row per fdinfo file).
[[nodiscard]] std::vector<IntelFdinfoClientRcs> GatherIntelFdinfoClientRcsFromPaths(
	const std::vector<std::string>& paths);

/// Sum per-client Xe RCS cycle deltas as a percentage of total cycle deltas, capped at 100%.
[[nodiscard]] double ComputeXeRcsUtilLoadPercent(const std::vector<IntelFdinfoClientRcs>& samples,
												 std::map<std::string, IntelFdinfoClientRcs>& previousByClient);
} // namespace pmon::lin::pcom
