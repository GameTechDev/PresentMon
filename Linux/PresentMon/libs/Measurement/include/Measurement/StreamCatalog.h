// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include "LogicalDeviceDescriptor.h"
#include "StreamEvent.h"
#include "StreamValueFormat.h"
#include "StreamPollSchedule.h"
#include <Measurement/StreamAggregationBinding.h>

#include <optional>
#include <string>
#include <vector>

namespace pmon::lin::msr {
/// Resolve-key requirements for a catalog stream (subscriptions and registry).
enum class StreamBindingRequirement
{
	None,
	WorkloadPid,
	LogicalDeviceId,
	Both,
};

/// Whether a catalog row appears in default loadout and frame CSV export.
enum class StreamVisibility
{
	Public,
	Private,
};

/// When a catalog row’s availability can be decided (for \c list-streams and tooling).
enum class StreamResolutionScope
{
	Host,
	Device,
	Workload,
};

/// Resolved availability for a catalog row in the current coordinator context.
enum class StreamCatalogAvailability
{
	/// Prerequisites (e.g. locked workload) are not satisfied yet.
	Pending,
	/// Endpoints probed and the stream is in the activatable registry.
	Available,
	/// Context is sufficient but the stream is not sampleable on this target/host.
	Unavailable,
};

/// How a resolved catalog stream is delivered to clients.
enum class StreamDelivery
{
	/// Time-series measurement samples via subscription and StreamEvent emission.
	Event,
	/// Session-stable measurement via StreamCoordinator::QueryStaticStream only (not subscribable).
	Static,
};

/// One catalog leaf under global or per-GPU scope.
struct CatalogStreamEntry
{
	/// Canonical public catalog id (shared namespace across providers).
	std::string catalogId;
	/// Legacy-compatible CSV column header when exported.
	std::string csvColumnName;
	/// Stable CSV column order (typically multiples of 100).
	int exportOrdinal = 0;
	StreamVisibility visibility = StreamVisibility::Public;
	/// Whether values arrive via subscription events or static query only.
	StreamDelivery delivery = StreamDelivery::Event;
	/// Assigned registry stream id when resolved and sampleable; unset for unavailable rows.
	std::optional<StreamId> streamId;
	/// Value encoding, units, and export/display scaling (providers declare; Reporting consumes).
	StreamValueFormat valueFormat{};
	/// Poll participation and period hints for session loadout and subscription validation.
	StreamPollSchedule pollSchedule{};
	/// Frame vs segment aggregation and completion (see StreamAggregationBinding.h).
	StreamAggregationBinding aggregationBinding = aggb::kSegmentDefault;
	/// Subscription resolve key (catalog list / loadout policy).
	StreamBindingRequirement streamBinding = StreamBindingRequirement::None;
	/// Availability in the current discovery context (\c list-streams \c status column).
	StreamCatalogAvailability availability = StreamCatalogAvailability::Unavailable;
};

[[nodiscard]] StreamResolutionScope ResolutionScopeForCatalogRow(StreamBindingRequirement binding);
[[nodiscard]] StreamCatalogAvailability ListCatalogAvailability(StreamBindingRequirement binding,
																bool providerMarkedAvailable, bool hasStreamId,
																bool workloadCatalogLocked);

/// Per-adapter section of the hierarchical catalog after logical device merge.
struct DeviceStreamCatalog
{
	/// Merged GPU identity for this section.
	LogicalDeviceDescriptor device{};
	/// Catalog leaves scoped to \p device.
	std::vector<CatalogStreamEntry> streams;
};

/// Hierarchical view of supported and available streams for UI, session loadout, and subscribe.
struct StreamCatalog
{
	/// Device-less (system / process) catalog leaves.
	std::vector<CatalogStreamEntry> global;
	/// GPU-scoped sections keyed by merged logical adapter.
	std::vector<DeviceStreamCatalog> devices;
};
} // namespace pmon::lin::msr
