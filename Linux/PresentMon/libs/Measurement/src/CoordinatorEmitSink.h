// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Measurement/IEventSink.h>
#include <Measurement/StreamEvent.h>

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

/// Coordinator-owned sink that forwards each emitted event to attached consumers.
class CoordinatorEmitSink final : public IEventSink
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
	/// Resets monotonic event/group/activity id sequences for a new capture session.
	void ResetSessionEventState() const;
private:
	/// Primary path: notify derived providers first, then fan out to subscribers.
	void DispatchFromProvider_(const StreamEvent& event);
	/// True when \p route should receive \p event (stream id match and non-null sink).
	[[nodiscard]] bool ShouldDeliver_(const StreamEvent& event, const SubscriptionRoute& route) const;
	/// Delivers \p event via subscription routes; deduplicates sinks when multiple routes match.
	void FanOutToSubscribers_(const StreamEvent& event);

	/// Active subscription routes rebuilt by the coordinator on subscribe/unsubscribe.
	std::vector<SubscriptionRoute> subscriptionRoutes_;
	/// Derived stream providers registered as pre-sinks on primary emissions.
	std::vector<IEventSink*> derivedPreSinks_;
};

/// Thin adapter so derived providers activate against `DispatchFromDerived` on the shared router.
class CoordinatorDerivedEmitSink final : public IEventSink
{
public:
	explicit CoordinatorDerivedEmitSink(CoordinatorEmitSink& router);

	/// Routes derived provider output without re-entering derived pre-sinks.
	void OnEvent(const StreamEvent& event) override;
private:
	/// Shared emit router that owns subscription routes and id allocation.
	CoordinatorEmitSink& router_;
};
} // namespace pmon::lin::msr
