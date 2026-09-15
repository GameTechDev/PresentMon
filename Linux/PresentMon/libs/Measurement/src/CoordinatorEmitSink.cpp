// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "CoordinatorEmitSink.h"

#include "Measurement/IEventSink.h"
#include "Measurement/StreamEvent.h"
#include "StreamEventIds.h"

#include <span>
#include <unordered_set>

namespace pmon::lin::msr {
CoordinatorDerivedEmitSink::CoordinatorDerivedEmitSink(CoordinatorEmitSink& router)
	: router_(router)
{}

void CoordinatorDerivedEmitSink::OnEvent(const StreamEvent& event) { router_.DispatchFromDerived(event); }

void CoordinatorEmitSink::SetDerivedPreSinks(const std::span<IEventSink* const> sinks)
{
	derivedPreSinks_.assign(sinks.begin(), sinks.end());
}

void CoordinatorEmitSink::SetSubscriptionRoutes(const std::span<const SubscriptionRoute> routes)
{
	subscriptionRoutes_.assign(routes.begin(), routes.end());
}

void CoordinatorEmitSink::ResetSessionEventState() const
{
	ResetStreamEventIdSequence();
	ResetGroupIdSequence();
	ResetActivityIdSequence();
}

bool CoordinatorEmitSink::ShouldDeliver_(const StreamEvent& event, const SubscriptionRoute& route) const
{
	return route.sink != nullptr && event.streamId == route.streamId;
}

void CoordinatorEmitSink::FanOutToSubscribers_(const StreamEvent& event)
{
	std::unordered_set<IEventSink*> delivered;
	for (const SubscriptionRoute& route : subscriptionRoutes_) {
		if (!ShouldDeliver_(event, route)) {
			continue;
		}
		if (delivered.insert(route.sink).second) {
			route.sink->OnEvent(event);
		}
	}
}

void CoordinatorEmitSink::DispatchFromProvider_(const StreamEvent& event)
{
	for (IEventSink* derived : derivedPreSinks_) {
		derived->OnEvent(event);
	}
	FanOutToSubscribers_(event);
}

void CoordinatorEmitSink::DispatchFromDerived(const StreamEvent& event) { FanOutToSubscribers_(event); }

void CoordinatorEmitSink::OnEvent(const StreamEvent& event) { DispatchFromProvider_(event); }
} // namespace pmon::lin::msr
