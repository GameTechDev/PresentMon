// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Measurement/LogicalDeviceDescriptor.h>
#include <Measurement/StreamCatalog.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace pmon::lin::ses {
/// Resolved subscription set built from catalog before a workload coordinator starts.
struct SessionLoadout
{
	/// One subscribed catalog stream (optional sample period and GPU scope after pick).
	struct Entry
	{
		std::string catalogId;
		std::optional<uint64_t> periodNs;
		/// Set for GPU-scoped metrics after session adapter pick; empty for CPU/system/present streams.
		std::optional<pmon::lin::msr::LogicalDeviceId> logicalDeviceId;
	};

	/// One frame CSV export column with query scope and binding metadata for static seeding.
	struct FrameExportColumn
	{
		pmon::lin::msr::CatalogStreamEntry leaf;
		std::optional<pmon::lin::msr::LogicalDeviceId> logicalDeviceId;
		pmon::lin::msr::StreamBindingRequirement streamBinding = pmon::lin::msr::StreamBindingRequirement::None;
	};

	std::vector<Entry> loadout;
	std::vector<FrameExportColumn> frameExportColumns;
	std::optional<pmon::lin::msr::LogicalDeviceId> sessionGpuId;
	bool includePresentMetrics = true;
};
} // namespace pmon::lin::ses
