// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include "IStreamProvider.h"
#include "StreamRegistry.h"
#include <Measurement/IEventSink.h>
#include <Measurement/StreamEvent.h>

#include <cstdint>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace pmon::lin::msr {
struct StreamCoordinatorImpl;

/// Base for derived metrics: implements `IEventSink` to consume upstream events and emit derived measurements.
class DerivedStreamProviderBase : public IDerivedStreamProvider, public IEventSink
{
public:
	DerivedStreamProviderBase(const StreamRegistry& registry, StreamCoordinatorImpl& coordinator);
	~DerivedStreamProviderBase() override = default;

	/// Registers derived bindings and refreshes upstream stream id and static caches.
	void ActivateStreamBinding(const ResolvedStreamBinding& binding, IEventSink& sink, WorkloadPid workloadPid,
							   std::optional<uint64_t> pollPeriodNs) override;
	/// Clears bindings and upstream caches for this derived provider instance.
	void DeactivateAllBindings() override;
	/// Filters upstream events by subscribed stream ids and forwards to `OnUpstreamStreamEvent`.
	void OnEvent(const StreamEvent& event) override;
protected:
	[[nodiscard]] const StreamRegistry& Registry() const { return registry_; }
	[[nodiscard]] StreamCoordinatorImpl& Coordinator() const { return coordinator_; }
	[[nodiscard]] std::span<const ResolvedStreamBinding> ActiveBindings() const { return bindings_; }
	/// Emits a derived measurement on the outbound sink with a fresh event id.
	void EmitDerivedMeasurement(StreamId streamId, TimestampNs timestampNs, StreamPayload value,
								GroupId groupId = GroupId{});
	/// Reads a cached static upstream double when the input catalog uses static delivery.
	[[nodiscard]] std::optional<double> CachedStaticDouble(std::string_view catalogId,
														   std::optional<LogicalDeviceId> logicalDeviceId) const;
	/// Subclass hook: compute derived output from an upstream event (after stream id filter).
	virtual void OnUpstreamStreamEvent(const StreamEvent& event) = 0;
private:
	/// Cache key for static upstream values (catalog id + optional GPU scope).
	struct StaticCacheKey_
	{
		/// Upstream catalog id for the static measurement row.
		std::string catalogId;
		/// GPU scope when the upstream row is adapter-bound.
		std::optional<LogicalDeviceId> logicalDeviceId;

		[[nodiscard]] bool operator==(const StaticCacheKey_& other) const
		{
			return catalogId == other.catalogId && logicalDeviceId == other.logicalDeviceId;
		}
	};

	struct StaticCacheKeyHash_
	{
		[[nodiscard]] std::size_t operator()(const StaticCacheKey_& key) const;
	};

	/// Rebuilds `upstreamStreamIds_` from active bindings and registry upstream metadata.
	void RebuildInputStreamIds_();
	/// Snapshots static upstream measurements via the coordinator for each active binding.
	void RefreshStaticUpstreamCache_();

	const StreamRegistry& registry_;
	StreamCoordinatorImpl& coordinator_;
	/// Outbound sink passed on first `Activate` (derived emit router).
	IEventSink* outboundSink_ = nullptr;
	/// All bindings activated on this provider instance in the current session.
	std::vector<ResolvedStreamBinding> bindings_;
	/// Upstream event stream ids this derived provider listens to (non-static inputs).
	std::unordered_set<StreamId, std::hash<StreamId>> upstreamStreamIds_;
	/// Latest static upstream values keyed by catalog id and logical device scope.
	std::unordered_map<StaticCacheKey_, StreamPayload, StaticCacheKeyHash_> staticUpstreamCache_;
	/// Serializes upstream event processing across independent producer threads.
	mutable std::mutex upstreamEventMutex_;
};
} // namespace pmon::lin::msr
