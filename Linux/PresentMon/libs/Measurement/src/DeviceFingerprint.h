// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <optional>
#include <string>

namespace pmon::lin::msr {
/// Coordinator-only correlation shape for merging provider device rows (not session identity).
struct DeviceFingerprint
{
	/// Linux sysfs PCI BDF (e.g. `0000:03:00.0`) when available for correlation.
	std::optional<std::string> pciBdf;
	/// Human-readable adapter name; may be filled from sysfs or `lspci` during resolve.
	std::string deviceName;

	[[nodiscard]] friend auto operator<=>(const DeviceFingerprint&, const DeviceFingerprint&) = default;

	/// Factory for a graphics adapter fingerprint with optional display name.
	[[nodiscard]] static DeviceFingerprint GraphicsAdapter(std::string pciBdf, std::string deviceName = {});
};

/// True when both fingerprints carry the same PCI BDF (logical device merge key).
[[nodiscard]] bool FingerprintsMerge(const DeviceFingerprint& a, const DeviceFingerprint& b);

/// Human-readable PCI device name from sysfs (`…/device`), or empty when unavailable.
[[nodiscard]] std::string ReadPciDeviceDisplayName(std::string_view pciBdf);
} // namespace pmon::lin::msr
