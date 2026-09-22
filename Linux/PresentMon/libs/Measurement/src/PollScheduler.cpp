// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "PollScheduler.h"

#include <CommonUtilities/MonotonicClock.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

namespace pmon::lin::msr {
namespace {
using pmon::lin::util::MonotonicNowNs;
}

PollScheduler::PollScheduler()
{
	thread_ = std::thread([this] { RunLoop_(); });
}

PollScheduler::~PollScheduler()
{
	stop_ = true;
	scheduleChanged_.notify_all();
	if (thread_.joinable()) {
		thread_.join();
	}
}

uint64_t PollScheduler::AddSubscription(const uint64_t periodNs, SubscriptionWakeHandler wakeHandler)
{
	std::lock_guard lock(mutex_);
	const uint64_t id = nextSubscriptionId_++;
	subscriptions_[id] = Subscription_{.periodNs = periodNs,
									   .nextWakeNs = (uint64_t)MonotonicNowNs() + periodNs,
									   .wakeHandler = std::move(wakeHandler)};
	scheduleChanged_.notify_all();
	return id;
}

void PollScheduler::RemoveSubscription(const uint64_t subscriptionId)
{
	std::lock_guard lock(mutex_);
	subscriptions_.erase(subscriptionId);
	scheduleChanged_.notify_all();
}

void PollScheduler::UpdateSubscriptionPeriod(const uint64_t subscriptionId, const uint64_t periodNs)
{
	std::lock_guard lock(mutex_);
	const auto it = subscriptions_.find(subscriptionId);
	if (it == subscriptions_.end()) {
		return;
	}
	it->second.periodNs = periodNs;
	scheduleChanged_.notify_all();
}

void PollScheduler::RequestImmediateWake(const uint64_t subscriptionId)
{
	std::lock_guard lock(mutex_);
	const auto it = subscriptions_.find(subscriptionId);
	if (it == subscriptions_.end()) {
		return;
	}
	it->second.nextWakeNs = 0;
	scheduleChanged_.notify_all();
}

void PollScheduler::RunWithCallbacksPaused(const std::function<void()>& action)
{
	const std::lock_guard callbackLock(callbackGate_);
	action();
}

void PollScheduler::NotifyScheduleChanged() { scheduleChanged_.notify_all(); }

void PollScheduler::OnTimeLocked_(const uint64_t nowNs, std::vector<DuePollWake_>& outWakes)
{
	for (auto& [id, sub] : subscriptions_) {
		if (sub.periodNs == 0 || !sub.wakeHandler) {
			continue;
		}
		if (sub.nextWakeNs == 0) {
			outWakes.push_back(DuePollWake_{.subscriptionId = id, .handler = sub.wakeHandler, .nowNs = nowNs});
			sub.nextWakeNs = nowNs + sub.periodNs;
			continue;
		}
		while (nowNs >= sub.nextWakeNs) {
			outWakes.push_back(DuePollWake_{.subscriptionId = id, .handler = sub.wakeHandler, .nowNs = nowNs});
			sub.nextWakeNs += sub.periodNs;
		}
	}
}

std::optional<uint64_t> PollScheduler::NextWakeNsLocked_() const
{
	std::optional<uint64_t> next;
	for (const auto& [id, sub] : subscriptions_) {
		(void)id;
		if (sub.nextWakeNs == 0) {
			continue;
		}
		if (!next || sub.nextWakeNs < *next) {
			next = sub.nextWakeNs;
		}
	}
	return next;
}

void PollScheduler::RunLoop_()
{
	while (!stop_) {
		const int64_t nowNs = MonotonicNowNs();
		std::vector<DuePollWake_> dueWakes;
		{
			std::lock_guard lock(mutex_);
			OnTimeLocked_(static_cast<uint64_t>(nowNs), dueWakes);
		}
		for (const DuePollWake_& wake : dueWakes) {
			const std::lock_guard callbackLock(callbackGate_);
			{
				const std::lock_guard lock(mutex_);
				if (stop_ || !subscriptions_.contains(wake.subscriptionId)) {
					continue;
				}
			}
			if (wake.handler) {
				wake.handler(wake.nowNs);
			}
		}

		std::optional<uint64_t> nextWake;
		{
			std::lock_guard lock(mutex_);
			nextWake = NextWakeNsLocked_();
		}

		if (!nextWake) {
			// No scheduled wakes: wait until a subscription is added or shutdown.
			std::unique_lock lock(mutex_);
			scheduleChanged_.wait_for(lock, std::chrono::milliseconds(100),
									  [this] { return stop_.load() || !subscriptions_.empty(); });
			continue;
		}

		const int64_t sleepNs = std::max<int64_t>(0, static_cast<int64_t>(*nextWake) - MonotonicNowNs());
		const auto sleepDuration = std::chrono::nanoseconds(std::min<int64_t>(sleepNs, 50'000'000LL));
		{
			std::unique_lock lock(mutex_);
			scheduleChanged_.wait_for(lock, sleepDuration, [this] { return stop_.load(); });
		}
	}
}
} // namespace pmon::lin::msr
