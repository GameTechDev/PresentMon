// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "PollScheduler.h"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <barrier>
#include <chrono>
#include <functional>
#include <cstdint>
#include <future>
#include <latch>
#include <mutex>
#include <thread>
#include <unordered_set>
#include <vector>

namespace msr = pmon::lin::msr;

namespace {
constexpr std::uint64_t kShortPeriodNs = 500'000ULL;

[[nodiscard]] bool WaitUntil(const std::function<bool()>& predicate, const std::chrono::milliseconds timeout)
{
	const auto deadline = std::chrono::steady_clock::now() + timeout;
	while (std::chrono::steady_clock::now() < deadline) {
		if (predicate()) {
			return true;
		}
		std::this_thread::sleep_for(std::chrono::microseconds(200));
	}
	return predicate();
}
} // namespace

TEST_CASE("PollScheduler concurrent AddSubscription yields unique ids", "[unit][ci][poll_scheduler]")
{
	msr::PollScheduler scheduler;
	std::mutex idsMutex;
	std::unordered_set<std::uint64_t> ids;
	std::atomic<int> failures{0};

	constexpr int kThreads = 12;
	constexpr int kAddsPerThread = 64;
	std::barrier start{kThreads + 1};

	std::vector<std::thread> threads;
	threads.reserve(kThreads);
	for (int t = 0; t < kThreads; ++t) {
		threads.emplace_back([&] {
			start.arrive_and_wait();
			for (int i = 0; i < kAddsPerThread; ++i) {
				const std::uint64_t id = scheduler.AddSubscription(kShortPeriodNs, [](std::uint64_t) {});
				{
					std::lock_guard lock(idsMutex);
					if (!ids.insert(id).second) {
						failures.fetch_add(1, std::memory_order_relaxed);
					}
				}
			}
		});
	}
	start.arrive_and_wait();
	for (std::thread& thread : threads) {
		thread.join();
	}

	REQUIRE(failures.load() == 0);
	REQUIRE(ids.size() == static_cast<std::size_t>(kThreads * kAddsPerThread));
}

TEST_CASE("PollScheduler concurrent add remove while waking", "[unit][ci][poll_scheduler]")
{
	msr::PollScheduler scheduler;
	std::atomic<std::size_t> wakeCount{0};

	const std::uint64_t id = scheduler.AddSubscription(
		kShortPeriodNs, [&](std::uint64_t) { wakeCount.fetch_add(1, std::memory_order_relaxed); });
	scheduler.RequestImmediateWake(id);

	std::atomic<bool> stop{false};
	std::thread remover([&] {
		while (!stop.load(std::memory_order_relaxed)) {
			scheduler.RemoveSubscription(id);
			const std::uint64_t newId = scheduler.AddSubscription(
				kShortPeriodNs, [&](std::uint64_t) { wakeCount.fetch_add(1, std::memory_order_relaxed); });
			scheduler.RequestImmediateWake(newId);
			std::this_thread::sleep_for(std::chrono::microseconds(50));
		}
	});

	const bool sawWakes = WaitUntil([&] { return wakeCount.load() >= 20; }, std::chrono::milliseconds(400));
	stop.store(true);
	remover.join();

	REQUIRE(sawWakes);
}

TEST_CASE("PollScheduler RunWithCallbacksPaused serializes overlapping lifecycle calls", "[unit][ci][poll_scheduler]")
{
	msr::PollScheduler scheduler;
	std::atomic<int> overlapAttempts{0};
	std::latch firstEntered{1};
	std::latch releaseFirst{1};

	std::thread first([&] {
		scheduler.RunWithCallbacksPaused([&] {
			firstEntered.count_down();
			releaseFirst.wait();
		});
	});
	firstEntered.wait();

	auto second = std::async(std::launch::async,
							 [&] { scheduler.RunWithCallbacksPaused([&] { overlapAttempts.fetch_add(1); }); });
	const std::future_status blocked = second.wait_for(std::chrono::milliseconds(25));
	releaseFirst.count_down();
	first.join();
	second.get();

	REQUIRE(blocked == std::future_status::timeout);
	REQUIRE(overlapAttempts.load() == 1);
}

TEST_CASE("PollScheduler immediate wake storm invokes handler without deadlock", "[unit][ci][poll_scheduler]")
{
	msr::PollScheduler scheduler;
	std::atomic<std::size_t> wakeCount{0};
	const std::uint64_t id = scheduler.AddSubscription(
		10'000'000ULL, [&](std::uint64_t) { wakeCount.fetch_add(1, std::memory_order_relaxed); });

	std::vector<std::thread> threads;
	for (int t = 0; t < 8; ++t) {
		threads.emplace_back([&] {
			for (int i = 0; i < 32; ++i) {
				scheduler.RequestImmediateWake(id);
			}
		});
	}
	for (std::thread& thread : threads) {
		thread.join();
	}

	const bool progressed = WaitUntil([&] { return wakeCount.load() >= 8; }, std::chrono::milliseconds(500));
	REQUIRE(progressed);
	scheduler.RemoveSubscription(id);
}

TEST_CASE("PollScheduler zero period subscription never wakes", "[unit][ci][poll_scheduler]")
{
	msr::PollScheduler scheduler;
	std::atomic<std::size_t> wakeCount{0};
	const std::uint64_t id =
		scheduler.AddSubscription(0, [&](std::uint64_t) { wakeCount.fetch_add(1, std::memory_order_relaxed); });
	scheduler.RequestImmediateWake(id);
	std::this_thread::sleep_for(std::chrono::milliseconds(50));
	REQUIRE(wakeCount.load() == 0);
	scheduler.RemoveSubscription(id);
}

TEST_CASE("PollScheduler remove during active callback eventually drains lifecycle pause", "[unit][ci][poll_scheduler]")
{
	msr::PollScheduler scheduler;
	std::latch inCallback{1};
	std::latch releaseCallback{1};
	std::atomic<bool> removed{false};

	const std::uint64_t id = scheduler.AddSubscription(1'000'000'000ULL, [&](std::uint64_t) {
		inCallback.count_down();
		releaseCallback.wait();
	});
	scheduler.RequestImmediateWake(id);
	inCallback.wait();

	auto lifecycle = std::async(std::launch::async, [&] {
		scheduler.RunWithCallbacksPaused([&] {
			scheduler.RemoveSubscription(id);
			removed.store(true);
		});
	});
	const std::future_status blocked = lifecycle.wait_for(std::chrono::milliseconds(15));
	releaseCallback.count_down();
	lifecycle.get();

	REQUIRE(blocked == std::future_status::timeout);
	REQUIRE(removed.load());
}

TEST_CASE("PollScheduler UpdateSubscriptionPeriod under concurrent RequestImmediateWake", "[unit][ci][poll_scheduler]")
{
	msr::PollScheduler scheduler;
	std::atomic<std::size_t> wakeCount{0};
	const std::uint64_t id = scheduler.AddSubscription(
		kShortPeriodNs, [&](std::uint64_t) { wakeCount.fetch_add(1, std::memory_order_relaxed); });

	std::atomic<bool> stop{false};
	std::thread mutator([&] {
		std::uint64_t period = kShortPeriodNs;
		while (!stop.load(std::memory_order_relaxed)) {
			period = (period == kShortPeriodNs) ? 750'000ULL : kShortPeriodNs;
			scheduler.UpdateSubscriptionPeriod(id, period);
			scheduler.RequestImmediateWake(id);
		}
	});

	const bool progressed = WaitUntil([&] { return wakeCount.load() >= 30; }, std::chrono::milliseconds(400));
	stop.store(true);
	mutator.join();
	scheduler.RemoveSubscription(id);

	REQUIRE(progressed);
}

TEST_CASE("PollScheduler destructor completes while wake callback observes StopRequested", "[unit][ci][poll_scheduler]")
{
	std::latch inCallback{1};

	std::thread destroyer([&] {
		msr::PollScheduler scheduler;
		const std::uint64_t id = scheduler.AddSubscription(1'000'000'000ULL, [&](const std::uint64_t) {
			inCallback.count_down();
			while (!scheduler.StopRequested()) {
				std::this_thread::yield();
			}
		});
		scheduler.RequestImmediateWake(id);
		inCallback.wait();
	});

	inCallback.wait();
	auto joinFuture = std::async(std::launch::async, [&] {
		if (destroyer.joinable()) {
			destroyer.join();
		}
	});
	const std::future_status joinStatus = joinFuture.wait_for(std::chrono::milliseconds(250));
	REQUIRE(joinStatus == std::future_status::ready);
	joinFuture.get();
}

TEST_CASE("PollScheduler lifecycle pause drains an active callback", "[unit][ci][poll_scheduler]")
{
	msr::PollScheduler scheduler;
	std::latch callbackEntered{1};
	std::latch releaseCallback{1};
	std::atomic<std::size_t> callbackCount{0};

	const std::uint64_t subscriptionId = scheduler.AddSubscription(1'000'000'000ULL, [&](const std::uint64_t) {
		callbackCount.fetch_add(1, std::memory_order_relaxed);
		callbackEntered.count_down();
		releaseCallback.wait();
	});
	scheduler.RequestImmediateWake(subscriptionId);
	callbackEntered.wait();

	auto lifecycle = std::async(std::launch::async, [&] {
		scheduler.RunWithCallbacksPaused([&] { scheduler.RemoveSubscription(subscriptionId); });
	});
	const std::future_status blockedStatus = lifecycle.wait_for(std::chrono::milliseconds(10));
	releaseCallback.count_down();
	lifecycle.get();

	REQUIRE(blockedStatus == std::future_status::timeout);
	REQUIRE(callbackCount.load(std::memory_order_relaxed) == 1);
}
