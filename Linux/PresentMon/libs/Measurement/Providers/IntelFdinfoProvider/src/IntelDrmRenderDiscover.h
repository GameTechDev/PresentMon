// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <string>
#include <vector>

namespace pmon::lin::pcom {
/// One Intel DRM render node and its PCI BDF.
struct IntelRenderNode
{
	/// DRM render node name (e.g. renderD128).
	std::string renderName;
	/// PCI bus/device/function (e.g. 0000:67:00.0).
	std::string pciBdf;
};

/// Lists renderD* nodes whose bound driver matches \p driverName (i915 or xe).
[[nodiscard]] std::vector<IntelRenderNode> DiscoverIntelRenderNodesForDriver(const std::string& driverName);
} // namespace pmon::lin::pcom
