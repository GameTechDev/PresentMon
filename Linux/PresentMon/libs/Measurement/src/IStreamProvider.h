// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include "DeviceFingerprint.h"
#include "MeasurementInternalIds.h"
#include <Measurement/StreamCatalog.h>
#include <Measurement/StreamValueFormat.h>
#include <Measurement/StreamPollSchedule.h>
#include <Measurement/StreamAggregationBinding.h>
#include <Measurement/IEventSink.h>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace pmon::lin::ipc {
class RawEventDispatcher;
}

namespace pmon::lin::msr {
class FrameClaimBus;
class IPresentSource;

/// Session services handed to every provider once, before activation. A null member means the session has no such
/// service (catalog-only coordinators have no present source).
struct ProviderServices
{
	/// Present source of the session, or null.
	IPresentSource* presentSource = nullptr;
	/// Frame channel dispatcher for record types beyond present, or null.
	ipc::RawEventDispatcher* frameEvents = nullptr;
	/// Bus that announces every ingested present, or null when no present provider is wired.
	FrameClaimBus* frameClaims = nullptr;
};

/// One catalog stream row returned from a provider’s device-scoped discovery.
struct ProviderStreamCatalogEntry
{
	/// Canonical catalog id.
	std::string catalogId;
	/// Legacy-compatible CSV column header when exported.
	std::string csvColumnName;
	/// Stable CSV column order (typically multiples of 100).
	int exportOrdinal = 0;
	StreamVisibility visibility = StreamVisibility::Public;
	/// Tie-break when multiple providers expose the same catalog id and scope.
	int priority = 0;
	/// Resolve-key requirements for subscriptions targeting this row.
	StreamBindingRequirement streamBinding = StreamBindingRequirement::None;
	/// Delivery mode (event-driven, polled, static snapshot, etc.).
	StreamDelivery delivery = StreamDelivery::Event;
	/// Upstream catalog ids for derived metrics; empty for primary sources.
	std::vector<std::string> inputCatalogIds;
	/// Set true when endpoint probing at discovery confirms the metric can be sampled now.
	bool available = false;
	/// CSV / summary formatting and unit semantics.
	StreamValueFormat valueFormat{};
	/// Poll participation and period hints for session loadout and subscription validation.
	StreamPollSchedule pollSchedule{};
	StreamAggregationBinding aggregationBinding = aggb::kSegmentDefault;
};

/// Device-scoped bundle of catalog entries from one provider discovery call.
struct ProviderDeviceCatalog
{
	/// Provider-local device identity; set with \p fingerprint for adapter-scoped rows, unset for device-less.
	std::optional<ProviderDeviceId> deviceId;
	/// Cross-provider correlation shape for coordinator merge; required when \p deviceId is set.
	std::optional<DeviceFingerprint> fingerprint;
	/// Catalog rows offered for this device (or system scope when device-less).
	std::vector<ProviderStreamCatalogEntry> streams;
};

/// Binding handed to a provider when the coordinator activates a resolved registry row.
struct ResolvedStreamBinding
{
	/// Assigned logical GPU id when the catalog row is scoped to an adapter.
	std::optional<LogicalDeviceId> logicalDeviceId;
	/// Coordinator-assigned stream id (stable for the resolve session).
	StreamId streamId{};
	/// Canonical catalog id for this binding.
	std::string catalogId;
	/// Provider-local device row when the binding is adapter-scoped.
	std::optional<ProviderDeviceId> providerDeviceId;
};

/// Source of measurements: discovers catalog rows and emits or answers static queries when activated.
class IStreamProvider
{
public:
	virtual ~IStreamProvider() = default;

	/// Short stable tag (e.g. `pmon_vulkan_present`) for logging and special-case wiring.
	[[nodiscard]] virtual std::string_view ProviderNamespace() const = 0;
	/// Enumerates device-scoped catalog proposals for the given discovery context.
	[[nodiscard]] virtual std::vector<ProviderDeviceCatalog> DiscoverStreamsByDevice(WorkloadPid workloadPid) = 0;
	/// Starts delivery for one resolved binding; coordinator calls once per binding in the active reconcile set (not
	/// per subscriber). Lifecycle calls (this and DeactivateAllBindings) must run inside
	/// PollScheduler::RunWithCallbacksPaused when the provider polls: poll callbacks read the same provider state.
	virtual void ActivateStreamBinding(const ResolvedStreamBinding& binding, IEventSink& sink, WorkloadPid workloadPid,
									   std::optional<uint64_t> pollPeriodNs) = 0;
	/// Tears down every binding on this provider instance (coordinator calls before the next reconcile pass). Same
	/// callback-pause requirement as ActivateStreamBinding.
	virtual void DeactivateAllBindings() = 0;

	/// Receives the session services once, before any activation (coordinator calls for every provider). Default:
	/// ignores them.
	virtual void BindSession(const ProviderServices&) {}
	/// Drops every session registration made by BindSession (frame listeners, dispatcher handlers). The coordinator
	/// calls it before it clears the present source. Default: no-op.
	virtual void UnbindSession() {}

	/// Optional one-shot read for static delivery rows; default returns no value.
	[[nodiscard]] virtual std::optional<StreamPayload> QueryStaticStream(const ResolvedStreamBinding& binding,
																		 WorkloadPid workloadPid)
	{
		(void)binding;
		(void)workloadPid;
		return std::nullopt;
	}
};

/// Marker for derived stream providers (subscribe to coordinator-routed inputs via `IEventSink`).
class IDerivedStreamProvider : public IStreamProvider
{
public:
	~IDerivedStreamProvider() override = default;
};
} // namespace pmon::lin::msr
