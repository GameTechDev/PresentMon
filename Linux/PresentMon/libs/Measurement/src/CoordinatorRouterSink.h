// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Measurement/IEventSink.h>
#include <Measurement/StreamEvent.h>

#include <functional>
#include <shared_mutex>
#include <span>
#include <vector>

namespace pmon::lin::msr {
/// Per-subscriber delivery rule: one catalog stream per route.
struct SubscriptionRoute
{
	/// Consumer that receives matching events.
	IEventSink* sink = nullptr;
	/// Resolved stream id from the registry (catalog + scope).
	StreamId streamId{};
};

/// Coordinator-owned router that forwards each emitted event to attached consumers.
class CoordinatorRouterSink final : public IEventSink
{
public:
	/// Default entry: primary provider events go through derived pre-sinks then subscribers.
	void OnEvent(const StreamEvent& event) override;
	/// Derived path: fan out to subscribers only (derived already consumed upstream).
	void DispatchFromDerived(const StreamEvent& event);
	/// Sinks that must see primary provider events before subscriber delivery (derived inputs).
	void SetDerivedPreSinks(std::span<IEventSink* const> sinks);
	/// Per-stream subscription table rebuilt by the coordinator on subscribe/unsubscribe.
	void SetSubscriptionRoutes(std::span<const SubscriptionRoute> routes);
	/// Runs provider lifecycle mutation under an exclusive route lock and clears derived pre-sinks.
	void ReconfigureProviders(const std::function<void()>& action);
private:
	/// Primary path: notify derived providers first, then fan out to subscribers.
	void DispatchFromProvider_(const StreamEvent& event);
	/// Delivers one event to each matching subscriber in the supplied immutable route snapshot.
	void FanOutToSubscribers_(const StreamEvent& event, std::span<const SubscriptionRoute> routes);

	/// Shared during fan-out; exclusive during route and derived pre-sink table mutation.
	mutable std::shared_mutex routeMutex_;
	/// Active subscription routes rebuilt by the coordinator.
	std::vector<SubscriptionRoute> subscriptionRoutes_;
	/// Derived providers that receive primary events before subscriber delivery.
	std::vector<IEventSink*> derivedPreSinks_;
};

/// Thin adapter so derived providers activate against `DispatchFromDerived` on the shared router.
class CoordinatorDerivedRouterSink final : public IEventSink
{
public:
	/// Binds the adapter to its coordinator-owned router.
	explicit CoordinatorDerivedRouterSink(CoordinatorRouterSink& router);

	/// Routes nested derived output without re-entering derived pre-sinks.
	void OnEvent(const StreamEvent& event) override;
private:
	/// Router that owns route configuration and dispatch locking.
	CoordinatorRouterSink& router_;
};
} // namespace pmon::lin::msr
