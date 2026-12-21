// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include "IEventSink.h"
#include "StreamEvent.h"
#include <Measurement/StreamCatalog.h>
#include <Measurement/StreamAggregationBinding.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace pmon::lin::msr {
class IPresentSource;
class IStreamProvider;

/// One stream to subscribe when batching via `SubscribeToStreams`.
struct StreamSubscribeRequest
{
	/// Canonical catalog id from `GetStreamCatalog()`.
	std::string_view catalogId;
	/// GPU scope when the catalog row is device-scoped; unset for device-less streams.
	std::optional<LogicalDeviceId> logicalDeviceId;
	/// Optional poll cadence override for event delivery.
	std::optional<uint64_t> pollPeriodNs;
};

/// Resolve metadata for a catalog row after coordinator probe (used for export seeding).
struct StreamResolvedDescriptor
{
	StreamBindingRequirement streamBinding = StreamBindingRequirement::None;
	StreamDelivery delivery = StreamDelivery::Event;
	std::optional<LogicalDeviceId> logicalDeviceId;
	std::string catalogId;
	StreamAggregationBinding aggregationBinding{};
};

/// Session facade for provider registration, catalog resolve, subscriptions, and static measurement queries.
class StreamCoordinator
{
public:
	/// Constructs a coordinator from custom provider instances (tests and alternate wiring).
	explicit StreamCoordinator(std::vector<std::unique_ptr<IStreamProvider>> providers);
	~StreamCoordinator();
	StreamCoordinator(const StreamCoordinator&) = delete;
	StreamCoordinator& operator=(const StreamCoordinator&) = delete;

	/// Production factory: registers bundled providers and wires the session's present source when non-null.
	[[nodiscard]] static std::unique_ptr<StreamCoordinator> CreateWithCoreProviders(
		IPresentSource* presentSource = nullptr);

	/// Returns the hierarchical stream catalog for the current resolve session; triggers lazy resolve when needed.
	[[nodiscard]] StreamCatalog GetStreamCatalog() const;
	/// Resolves workload-bound static catalog rows for \p workloadPid and refreshes the cached catalog view.
	void MaterializeWorkloadStaticStreams(int workloadPid);
	/// Subscribes to many event streams then activates providers once (derived upstreams included).
	void SubscribeToStreams(std::span<const StreamSubscribeRequest> requests, IEventSink& sink);
	/// Runs \p body while present ingest is paused, so no present is partly emitted during it. Use it to toggle
	/// sinks that gate on recording. \p body must only call sink setters: calling coordinator methods from it can
	/// deadlock with activation, which takes the resolve lock before the ingest pause.
	void WithPresentIngestPaused(const std::function<void()>& body);
	/// One-shot read for catalog rows with static delivery; empty when unavailable or unknown scope.
	[[nodiscard]] std::optional<StreamPayload> QueryStaticStream(
		std::string_view catalogId, std::optional<LogicalDeviceId> logicalDeviceId = std::nullopt) const;
	/// Registry row for a resolved stream id (binding, delivery, scope).
	[[nodiscard]] std::optional<StreamResolvedDescriptor> DescribeStream(StreamId streamId) const;
private:
	friend struct StreamCoordinatorImpl;
	struct Impl;
	explicit StreamCoordinator(std::unique_ptr<Impl> impl);

	/// Opaque coordinator implementation (registry, activation, catalog cache).
	std::unique_ptr<Impl> impl_;
};
} // namespace pmon::lin::msr
