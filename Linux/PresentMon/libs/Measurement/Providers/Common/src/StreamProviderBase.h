// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include "IStreamProvider.h"
#include <Measurement/StreamEvent.h>
#include "PollScheduler.h"
#include "StreamFormatPresets.h"
#include "StreamPollPresets.h"

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace pmon::lin::msr {
/// How a polled stream bootstraps its first samples after activation.
enum class PollBootstrapKind
{
	None,
	ImmediateSample,
	DeltaFastPollSequence,
};

/// Shared activate/deactivate and poll-scheduler wiring for primary (non-derived) stream providers.
///
/// Thread contract: this base class is not internally synchronized. When the provider has a PollScheduler, every
/// ActivateStreamBinding and DeactivateAllBindings call must run inside PollScheduler::RunWithCallbacksPaused, which
/// keeps poll callbacks (InvokePollStream_ and OnPollStream_ in subclasses) from running concurrently with lifecycle
/// changes. StreamCoordinator already does this; tests that drive a provider directly must do the same.
class StreamProviderBase : public IStreamProvider
{
public:
	/// Default construction without poll scheduling (event-only providers).
	StreamProviderBase() = default;
	/// Associates periodic poll wakes with \p pollScheduler for polled catalog rows.
	explicit StreamProviderBase(PollScheduler& pollScheduler);
	~StreamProviderBase() override = default;

	/// Records \p binding, wires poll subscription when needed, and stores the active emit sink.
	void ActivateStreamBinding(const ResolvedStreamBinding& binding, IEventSink& sink, WorkloadPid workloadPid,
							   std::optional<uint64_t> pollPeriodNs) override;
	/// Clears all bindings and poll subscriptions for this provider instance.
	void DeactivateAllBindings() override;
protected:
	/// Builds a `StreamEvent` with allocated ids and forwards to the active sink.
	void EmitMeasurement(StreamId streamId, TimestampNs timestampNs, StreamPayload value, GroupId groupId = GroupId{},
						 ActivityId activityId = ActivityId{});
	[[nodiscard]] WorkloadPid BoundWorkloadPid() const { return boundWorkloadPid_; }
	/// Called when activate context reports a new workload PID while bindings exist.
	virtual void OnBoundWorkloadPidChanged(WorkloadPid workloadPid);
	[[nodiscard]] const ResolvedStreamBinding* FindBinding(std::string_view catalogId,
														   std::optional<LogicalDeviceId> logicalDeviceId) const;
	[[nodiscard]] const ResolvedStreamBinding* FindBinding(StreamId streamId) const;
	[[nodiscard]] std::span<const ResolvedStreamBinding> ActiveBindings() const { return bindings_; }
	[[nodiscard]] virtual PollBootstrapKind PollBootstrapKindForBinding_(const ResolvedStreamBinding& binding) const;
private:
	/// Poll tick hook; subclasses override to sample and emit.
	virtual void OnPollStream_(StreamId streamId, uint64_t nowNs);
	void AddPollSubscription_(const ResolvedStreamBinding& binding, std::optional<uint64_t> pollPeriodNs);
	void ClearPollSubscriptions_();
	void InvokePollStream_(StreamId streamId, uint64_t nowNs);
	void BeginPollBootstrap_(const ResolvedStreamBinding& binding, uint64_t schedulerSubscriptionId,
							 uint64_t sessionPeriodNs);

	struct PollBootstrapState_
	{
		unsigned remainingFastWakes = 0;
		uint64_t restorePeriodNs = 0;
	};

	/// Non-null when this provider registers periodic poll wakes.
	PollScheduler* pollScheduler_ = nullptr;
	/// Stream id -> poll scheduler subscription id.
	std::unordered_map<StreamId, uint64_t, std::hash<StreamId>> pollSubscriptionByStreamId_;
	/// Fast-poll bootstrap countdown per stream (delta-based metrics).
	std::unordered_map<StreamId, PollBootstrapState_, std::hash<StreamId>> pollBootstrapByStreamId_;
	/// Coordinator emit sink set on first activate.
	IEventSink* sink_ = nullptr;
	WorkloadPid boundWorkloadPid_{};
	std::vector<ResolvedStreamBinding> bindings_;
};
} // namespace pmon::lin::msr
