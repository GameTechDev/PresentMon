// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "CoordinatorRouterSink.h"

#include "Measurement/IEventSink.h"
#include "Measurement/StreamEvent.h"

#include <mutex>
#include <span>

namespace pmon::lin::msr {
namespace {
thread_local std::span<const SubscriptionRoute> gNestedDispatchRoutes{};
}

CoordinatorDerivedRouterSink::CoordinatorDerivedRouterSink(CoordinatorRouterSink& router)
	: router_(router)
{}

void CoordinatorDerivedRouterSink::OnEvent(const StreamEvent& event) { router_.DispatchFromDerived(event); }

void CoordinatorRouterSink::SetDerivedPreSinks(const std::span<IEventSink* const> sinks)
{
	const std::unique_lock lock(routeMutex_);
	derivedPreSinks_.assign(sinks.begin(), sinks.end());
}

void CoordinatorRouterSink::SetSubscriptionRoutes(const std::span<const SubscriptionRoute> routes)
{
	const std::unique_lock lock(routeMutex_);
	subscriptionRoutes_.assign(routes.begin(), routes.end());
}

void CoordinatorRouterSink::ReconfigureProviders(const std::function<void()>& action)
{
	const std::unique_lock lock(routeMutex_);
	action();
	derivedPreSinks_.clear();
}

void CoordinatorRouterSink::FanOutToSubscribers_(const StreamEvent& event,
												 const std::span<const SubscriptionRoute> routes)
{
	for (const SubscriptionRoute& route : routes) {
		if (route.sink == nullptr || event.streamId != route.streamId) {
			continue;
		}
		route.sink->OnEvent(event);
	}
}

void CoordinatorRouterSink::DispatchFromProvider_(const StreamEvent& event)
{
	std::shared_lock lock(routeMutex_);
	std::vector<IEventSink*> derivedCopy = derivedPreSinks_;
	std::vector<SubscriptionRoute> routesCopy = subscriptionRoutes_;
	gNestedDispatchRoutes = routesCopy;
	struct NestedRoutesGuard
	{
		~NestedRoutesGuard() { gNestedDispatchRoutes = {}; }
	} nestedRoutesGuard;

	for (IEventSink* derived : derivedCopy) {
		derived->OnEvent(event);
	}
	FanOutToSubscribers_(event, routesCopy);
}

void CoordinatorRouterSink::DispatchFromDerived(const StreamEvent& event)
{
	FanOutToSubscribers_(event, gNestedDispatchRoutes);
}

void CoordinatorRouterSink::OnEvent(const StreamEvent& event) { DispatchFromProvider_(event); }
} // namespace pmon::lin::msr
