// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Measurement/IEventSink.h>
#include <Measurement/StreamCatalog.h>
#include <Measurement/StreamCoordinator.h>
#include <Session/SessionLoadout.h>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace pmon::lin::ses {
[[nodiscard]] std::vector<SessionLoadout::Entry> DefaultSessionLoadout(const pmon::lin::msr::StreamCatalog& catalog,
																	   bool includePresent = true);

/// Public catalog rows for frame CSV export (session static prefix + subscribed event metrics).
[[nodiscard]] std::vector<SessionLoadout::FrameExportColumn> BuildFrameExportColumns(
	const pmon::lin::msr::StreamCatalog& catalog, std::span<const SessionLoadout::Entry> loadout,
	std::optional<pmon::lin::msr::LogicalDeviceId> sessionGpu, const pmon::lin::msr::StreamCoordinator& coordinator,
	bool allPublicColumns = false);

/// Applies optional session GPU scope to a template loadout (device-less rows unchanged).
[[nodiscard]] std::vector<SessionLoadout::Entry> ApplySessionGpuToLoadout(
	std::span<const SessionLoadout::Entry> templateLoadout, const pmon::lin::msr::StreamCatalog& catalog,
	std::optional<pmon::lin::msr::LogicalDeviceId> sessionGpu);

[[nodiscard]] std::optional<pmon::lin::msr::LogicalDeviceId> PickSessionGpu(
	std::span<const SessionLoadout::Entry> templateLoadout, const pmon::lin::msr::StreamCatalog& catalog);

void AppendSubscriptionsFromLoadout(pmon::lin::msr::StreamCoordinator& coordinator, pmon::lin::msr::IEventSink& sink,
									std::span<const SessionLoadout::Entry> loadout,
									const pmon::lin::msr::StreamCatalog& catalog,
									std::unordered_map<std::uint32_t, std::string>& streamIdToCatalogId);

/// Subscribes private present-correlation streams (e.g. `#present_start_ms`) and maps them for frame aggregation.
void AppendPresentCorrelationSubscriptions(pmon::lin::msr::StreamCoordinator& coordinator,
										   pmon::lin::msr::IEventSink& sink,
										   const pmon::lin::msr::StreamCatalog& catalog,
										   std::unordered_map<std::uint32_t, std::string>& streamIdToCatalogId);
} // namespace pmon::lin::ses
