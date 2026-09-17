// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "StreamProviderBase.h"

#include "MeasurementInternalIds.h"
#include "ProviderPollDefaults.h"
#include "Measurement/IEventSink.h"
#include "Measurement/StreamEvent.h"
#include "PollScheduler.h"
#include "StreamEventIds.h"

#include <CommonUtilities/MonotonicClock.h>

#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>

namespace pmon::lin::msr {
namespace {
using pmon::lin::util::MonotonicNowNs;
}

StreamProviderBase::StreamProviderBase(PollScheduler& pollScheduler)
	: pollScheduler_(&pollScheduler)
{}

PollBootstrapKind StreamProviderBase::PollBootstrapKindForBinding_(const ResolvedStreamBinding&) const
{
	return PollBootstrapKind::None;
}

void StreamProviderBase::ActivateStreamBinding(const ResolvedStreamBinding& binding, IEventSink& sink,
											   const WorkloadPid workloadPid,
											   const std::optional<uint64_t> pollPeriodNs)
{
	const WorkloadPid previousPid = boundWorkloadPid_;
	if (sink_ == nullptr) {
		sink_ = &sink;
	}
	boundWorkloadPid_ = workloadPid;
	bindings_.push_back(binding);
	if (previousPid.value != workloadPid.value) {
		OnBoundWorkloadPidChanged(workloadPid);
	}
	AddPollSubscription_(binding, pollPeriodNs);
}

void StreamProviderBase::DeactivateAllBindings()
{
	ClearPollSubscriptions_();
	sink_ = nullptr;
	bindings_.clear();
}

void StreamProviderBase::InvokePollStream_(const StreamId streamId, const uint64_t nowNs)
{
	if (sink_ == nullptr) {
		return;
	}
	OnPollStream_(streamId, nowNs);
	const auto bootstrapIt = pollBootstrapByStreamId_.find(streamId);
	if (bootstrapIt == pollBootstrapByStreamId_.end() || bootstrapIt->second.remainingFastWakes == 0) {
		return;
	}
	--bootstrapIt->second.remainingFastWakes;
	if (bootstrapIt->second.remainingFastWakes != 0) {
		return;
	}
	const uint64_t restorePeriodNs = bootstrapIt->second.restorePeriodNs;
	pollBootstrapByStreamId_.erase(bootstrapIt);
	const auto subIt = pollSubscriptionByStreamId_.find(streamId);
	if (pollScheduler_ != nullptr && subIt != pollSubscriptionByStreamId_.end()) {
		pollScheduler_->UpdateSubscriptionPeriod(subIt->second, restorePeriodNs);
		pollScheduler_->NotifyScheduleChanged();
	}
}

void StreamProviderBase::BeginPollBootstrap_(const ResolvedStreamBinding& binding,
											 const uint64_t schedulerSubscriptionId, const uint64_t sessionPeriodNs)
{
	const PollBootstrapKind kind = PollBootstrapKindForBinding_(binding);
	if (kind == PollBootstrapKind::None || pollScheduler_ == nullptr) {
		return;
	}
	if (kind == PollBootstrapKind::ImmediateSample) {
		InvokePollStream_(binding.streamId, MonotonicNowNs());
		return;
	}
	pollBootstrapByStreamId_[binding.streamId] = PollBootstrapState_{
		.remainingFastWakes = pmon::lin::pcom::kProviderDeltaBootstrapPollCount, .restorePeriodNs = sessionPeriodNs};
	pollScheduler_->UpdateSubscriptionPeriod(schedulerSubscriptionId, pmon::lin::pcom::kProviderFastPollPeriodNs);
	pollScheduler_->RequestImmediateWake(schedulerSubscriptionId);
	pollScheduler_->NotifyScheduleChanged();
}

void StreamProviderBase::AddPollSubscription_(const ResolvedStreamBinding& binding,
											  const std::optional<uint64_t> pollPeriodNs)
{
	if (pollScheduler_ == nullptr || !pollPeriodNs) {
		return;
	}
	const StreamId streamId = binding.streamId;
	if (pollSubscriptionByStreamId_.contains(streamId)) {
		pollScheduler_->UpdateSubscriptionPeriod(pollSubscriptionByStreamId_[streamId], *pollPeriodNs);
		pollScheduler_->NotifyScheduleChanged();
		return;
	}
	const uint64_t subscriptionId = pollScheduler_->AddSubscription(
		*pollPeriodNs, [this, streamId](const uint64_t nowNs) { InvokePollStream_(streamId, nowNs); });
	pollSubscriptionByStreamId_[streamId] = subscriptionId;
	pollScheduler_->NotifyScheduleChanged();
	BeginPollBootstrap_(binding, subscriptionId, *pollPeriodNs);
}

void StreamProviderBase::ClearPollSubscriptions_()
{
	pollBootstrapByStreamId_.clear();
	if (pollScheduler_ == nullptr) {
		pollSubscriptionByStreamId_.clear();
		return;
	}
	for (const auto& [streamId, subscriptionId] : pollSubscriptionByStreamId_) {
		(void)streamId;
		pollScheduler_->RemoveSubscription(subscriptionId);
	}
	pollSubscriptionByStreamId_.clear();
	pollScheduler_->NotifyScheduleChanged();
}

void StreamProviderBase::OnPollStream_(StreamId, uint64_t) {}

void StreamProviderBase::OnBoundWorkloadPidChanged(const WorkloadPid) {}

void StreamProviderBase::EmitMeasurement(const StreamId streamId, const TimestampNs timestampNs, StreamPayload value,
										 const GroupId groupId, const ActivityId activityId)
{
	if (sink_ == nullptr) {
		return;
	}
	sink_->OnEvent(StreamEvent{.eventId = AllocateStreamEventId(),
							   .groupId = groupId,
							   .activityId = activityId,
							   .streamId = streamId,
							   .timestampNs = timestampNs,
							   .value = std::move(value)});
}

const ResolvedStreamBinding* StreamProviderBase::FindBinding(const std::string_view catalogId,
															 const std::optional<LogicalDeviceId> logicalDeviceId) const
{
	for (const auto& binding : bindings_) {
		if (binding.catalogId != catalogId) {
			continue;
		}
		if (logicalDeviceId) {
			if (!binding.logicalDeviceId || *binding.logicalDeviceId != *logicalDeviceId) {
				continue;
			}
		} else if (binding.logicalDeviceId) {
			continue;
		}
		return &binding;
	}
	return nullptr;
}

const ResolvedStreamBinding* StreamProviderBase::FindBinding(const StreamId streamId) const
{
	for (const auto& binding : bindings_) {
		if (binding.streamId == streamId) {
			return &binding;
		}
	}
	return nullptr;
}
} // namespace pmon::lin::msr
