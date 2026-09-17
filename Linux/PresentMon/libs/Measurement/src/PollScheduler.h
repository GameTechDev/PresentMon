// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <unordered_map>

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

namespace pmon::lin::msr {
/// Shared wake scheduler for provider polling subscriptions (background thread).
class PollScheduler
{
public:
	/// Starts the background run loop thread.
	PollScheduler();
	/// Signals stop and joins the run loop thread.
	~PollScheduler();

	PollScheduler(const PollScheduler&) = delete;
	PollScheduler& operator=(const PollScheduler&) = delete;

	/// Invoked when a subscription period is due (monotonic \p nowNs).
	using SubscriptionWakeHandler = std::function<void(uint64_t nowNs)>;

	/// Registers a periodic subscription with \p wakeHandler; returns a session-local subscription id.
	[[nodiscard]] uint64_t AddSubscription(uint64_t periodNs, SubscriptionWakeHandler wakeHandler);
	/// Removes a subscription; no-op if id is unknown.
	void RemoveSubscription(uint64_t subscriptionId);
	/// Changes period and reschedules next wake from now (implementation-defined anchor).
	void UpdateSubscriptionPeriod(uint64_t subscriptionId, uint64_t periodNs);
	/// Schedules the next scheduler pass to treat the subscription as due immediately.
	void RequestImmediateWake(uint64_t subscriptionId);
	/// Runs lifecycle mutation after active callbacks finish and prevents new callbacks until it returns.
	/// Must not be called from a subscription wake handler.
	void RunWithCallbacksPaused(const std::function<void()>& action);
	/// Wakes the scheduler thread to recompute sleep (after subscription set changes).
	void NotifyScheduleChanged();
	/// True after shutdown has been requested; wake handlers may spin briefly then return.
	[[nodiscard]] bool StopRequested() const { return stop_.load(std::memory_order_acquire); }
private:
	/// One periodic wake slot tracked by the run loop.
	struct Subscription_
	{
		/// Requested period in nanoseconds; zero disables wakes for this id.
		uint64_t periodNs = 0;
		/// Next monotonic wake time; zero means “fire immediately on next OnTimeLocked_ pass”.
		uint64_t nextWakeNs = 0;
		/// Provider-owned callback; empty skips dispatch for this id.
		SubscriptionWakeHandler wakeHandler;
	};

	/// Background thread entry: sleep until next due subscription, then invoke handler.
	void RunLoop_();
	/// One due poll callback collected under mutex and invoked outside the lock.
	struct DuePollWake_
	{
		/// Subscription that produced this wake; used to discard canceled callbacks.
		uint64_t subscriptionId = 0;
		/// Callback copied from the subscription table.
		SubscriptionWakeHandler handler;
		/// Monotonic sample time passed to the callback.
		uint64_t nowNs = 0;
	};

	/// Dispatches wakeHandler for all subscriptions due at \p nowNs; caller must hold mutex_.
	void OnTimeLocked_(uint64_t nowNs, std::vector<DuePollWake_>& outWakes);
	/// Earliest nextWakeNs among subscriptions, or empty when none are scheduled.
	[[nodiscard]] std::optional<uint64_t> NextWakeNsLocked_() const;

	/// Monotonic id generator for AddSubscription.
	uint64_t nextSubscriptionId_ = 1;
	/// Active subscriptions keyed by session-local id.
	std::unordered_map<uint64_t, Subscription_> subscriptions_;
	/// Thread running RunLoop_.
	std::thread thread_;
	/// Protects subscriptions_ and condition waits.
	std::mutex mutex_;
	/// Serializes callback execution with provider lifecycle mutation.
	std::mutex callbackGate_;
	/// Notified when subscriptions change or shutdown is requested.
	std::condition_variable scheduleChanged_;
	/// Set true in destructor to exit RunLoop_.
	std::atomic<bool> stop_{false};
};
} // namespace pmon::lin::msr
