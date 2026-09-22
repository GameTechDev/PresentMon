// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "CallbackEventSink.h"
#include "CoordinatorRouterSink.h"

#include <Measurement/StreamEvent.h>

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <barrier>
#include <stdexcept>
#include <chrono>
#include <future>
#include <latch>
#include <thread>
#include <variant>
#include <vector>

namespace msr = pmon::lin::msr;

namespace {
msr::StreamEvent MakeEvent(const msr::StreamId streamId, const double value = 1.0)
{
	return msr::StreamEvent{.eventId = msr::EventId{1}, .streamId = streamId, .value = value};
}
} // namespace

TEST_CASE("CoordinatorRouterSink concurrent primary dispatch fan-out", "[unit][ci][coordinator_router_sink]")
{
	msr::CoordinatorRouterSink router;
	const msr::StreamId streamId{42};
	std::atomic<std::size_t> deliveries{0};
	msr::CallbackEventSink sink{[&](const msr::StreamEvent event) {
		if (event.streamId == streamId) {
			deliveries.fetch_add(1, std::memory_order_relaxed);
		}
	}};
	const std::vector<msr::SubscriptionRoute> routes{{.sink = &sink, .streamId = streamId}};
	router.SetSubscriptionRoutes(routes);

	constexpr int kThreads = 10;
	constexpr int kEventsPerThread = 80;
	std::barrier start{kThreads + 1};
	std::vector<std::thread> threads;
	for (int t = 0; t < kThreads; ++t) {
		threads.emplace_back([&] {
			start.arrive_and_wait();
			for (int i = 0; i < kEventsPerThread; ++i) {
				router.OnEvent(MakeEvent(streamId, static_cast<double>(i)));
			}
		});
	}
	start.arrive_and_wait();
	for (std::thread& thread : threads) {
		thread.join();
	}

	REQUIRE(deliveries.load() == static_cast<std::size_t>(kThreads * kEventsPerThread));
}

TEST_CASE("CoordinatorRouterSink reconfiguration blocks until primary dispatch finishes",
		  "[unit][ci][coordinator_router_sink]")
{
	msr::CoordinatorRouterSink router;
	std::latch inSubscriber{1};
	std::latch releaseSubscriber{1};
	const msr::StreamId streamId{7};
	msr::CallbackEventSink sink{[&](const msr::StreamEvent) {
		inSubscriber.count_down();
		releaseSubscriber.wait();
	}};
	const std::vector<msr::SubscriptionRoute> routes{{.sink = &sink, .streamId = streamId}};
	router.SetSubscriptionRoutes(routes);

	std::thread dispatch([&] { router.OnEvent(MakeEvent(streamId)); });
	inSubscriber.wait();

	auto reconfig = std::async(std::launch::async, [&] {
		const std::vector<msr::SubscriptionRoute> emptyRoutes;
		router.SetSubscriptionRoutes(emptyRoutes);
	});
	const std::future_status blocked = reconfig.wait_for(std::chrono::milliseconds(20));
	releaseSubscriber.count_down();
	dispatch.join();
	reconfig.get();

	REQUIRE(blocked == std::future_status::timeout);
}

TEST_CASE("CoordinatorRouterSink derived pre-sink runs before subscriber on single-threaded dispatch",
		  "[unit][ci][coordinator_router_sink]")
{
	msr::CoordinatorRouterSink router;
	const msr::StreamId streamId{3};
	std::atomic<int> orderViolations{0};
	std::atomic<int> derivedCount{0};
	std::atomic<int> subscriberCount{0};
	std::atomic<int> dispatchStage{0};

	class OrderTrackingDerived final : public msr::IEventSink
	{
	public:
		explicit OrderTrackingDerived(std::atomic<int>& derived, std::atomic<int>& violations, std::atomic<int>& stage)
			: derived_(derived)
			, violations_(violations)
			, stage_(stage)
		{}

		void OnEvent(const msr::StreamEvent&) override
		{
			if (stage_.load(std::memory_order_relaxed) != 0) {
				violations_.fetch_add(1, std::memory_order_relaxed);
			}
			stage_.store(1, std::memory_order_relaxed);
			derived_.fetch_add(1, std::memory_order_relaxed);
		}
	private:
		std::atomic<int>& derived_;
		std::atomic<int>& violations_;
		std::atomic<int>& stage_;
	};

	OrderTrackingDerived derivedSink{derivedCount, orderViolations, dispatchStage};
	msr::CallbackEventSink subscriber{[&](const msr::StreamEvent) {
		if (dispatchStage.load(std::memory_order_relaxed) != 1) {
			orderViolations.fetch_add(1, std::memory_order_relaxed);
		}
		dispatchStage.store(0, std::memory_order_relaxed);
		subscriberCount.fetch_add(1, std::memory_order_relaxed);
	}};
	msr::IEventSink* derivedPtr = &derivedSink;
	const std::vector<msr::IEventSink*> derivedSinks{derivedPtr};
	router.SetDerivedPreSinks(derivedSinks);
	const std::vector<msr::SubscriptionRoute> subscriberRoutes{{.sink = &subscriber, .streamId = streamId}};
	router.SetSubscriptionRoutes(subscriberRoutes);

	for (int i = 0; i < 300; ++i) {
		router.OnEvent(MakeEvent(streamId));
	}

	REQUIRE(orderViolations.load() == 0);
	REQUIRE(derivedCount.load() == subscriberCount.load());
	REQUIRE(derivedCount.load() == 300);
}

TEST_CASE("CoordinatorRouterSink derived and subscriber counts match under concurrent dispatch",
		  "[unit][ci][coordinator_router_sink]")
{
	msr::CoordinatorRouterSink router;
	const msr::StreamId streamId{3};
	std::atomic<int> derivedCount{0};
	std::atomic<int> subscriberCount{0};

	class CountingDerived final : public msr::IEventSink
	{
	public:
		explicit CountingDerived(std::atomic<int>& derived)
			: derived_(derived)
		{}

		void OnEvent(const msr::StreamEvent&) override { derived_.fetch_add(1, std::memory_order_relaxed); }
	private:
		std::atomic<int>& derived_;
	};

	CountingDerived derivedSink{derivedCount};
	msr::CallbackEventSink subscriber{
		[&](const msr::StreamEvent) { subscriberCount.fetch_add(1, std::memory_order_relaxed); }};
	msr::IEventSink* derivedPtr = &derivedSink;
	const std::vector<msr::IEventSink*> derivedSinks{derivedPtr};
	router.SetDerivedPreSinks(derivedSinks);
	const std::vector<msr::SubscriptionRoute> subscriberRoutes{{.sink = &subscriber, .streamId = streamId}};
	router.SetSubscriptionRoutes(subscriberRoutes);

	std::vector<std::thread> threads;
	for (int t = 0; t < 6; ++t) {
		threads.emplace_back([&] {
			for (int i = 0; i < 50; ++i) {
				router.OnEvent(MakeEvent(streamId));
			}
		});
	}
	for (std::thread& thread : threads) {
		thread.join();
	}

	REQUIRE(derivedCount.load() == subscriberCount.load());
	REQUIRE(derivedCount.load() == 300);
}

TEST_CASE("CoordinatorRouterSink DispatchFromDerived during nested primary dispatch",
		  "[unit][ci][coordinator_router_sink]")
{
	msr::CoordinatorRouterSink router;
	const msr::StreamId streamId{11};
	std::atomic<std::size_t> derivedDeliveries{0};
	std::atomic<std::size_t> subscriberDeliveries{0};

	class NestedDerived final : public msr::IEventSink
	{
	public:
		NestedDerived(msr::CoordinatorRouterSink& router, msr::StreamId streamId, std::atomic<std::size_t>& derivedOut)
			: router_(router)
			, streamId_(streamId)
			, derivedOut_(derivedOut)
		{}

		void OnEvent(const msr::StreamEvent&) override
		{
			derivedOut_.fetch_add(1, std::memory_order_relaxed);
			router_.DispatchFromDerived(MakeEvent(streamId_, 99.0));
		}
	private:
		msr::CoordinatorRouterSink& router_;
		msr::StreamId streamId_;
		std::atomic<std::size_t>& derivedOut_;
	};

	NestedDerived nested{router, streamId, derivedDeliveries};
	msr::CallbackEventSink subscriber{[&](const msr::StreamEvent event) {
		if (std::holds_alternative<double>(event.value) && std::get<double>(event.value) == 99.0) {
			subscriberDeliveries.fetch_add(1, std::memory_order_relaxed);
		}
	}};
	msr::IEventSink* nestedPtr = &nested;
	const std::vector<msr::IEventSink*> nestedSinks{nestedPtr};
	router.SetDerivedPreSinks(nestedSinks);
	const std::vector<msr::SubscriptionRoute> nestedRoutes{{.sink = &subscriber, .streamId = streamId}};
	router.SetSubscriptionRoutes(nestedRoutes);

	for (int i = 0; i < 40; ++i) {
		router.OnEvent(MakeEvent(streamId));
	}

	REQUIRE(derivedDeliveries.load() == 40);
	REQUIRE(subscriberDeliveries.load() == 40);
}

TEST_CASE("CoordinatorRouterSink subscriber exception still finishes dispatch admission",
		  "[unit][ci][coordinator_router_sink]")
{
	msr::CoordinatorRouterSink router;
	const msr::StreamId streamId{5};
	msr::CallbackEventSink throwingSink{[&](const msr::StreamEvent) { throw std::runtime_error("fail"); }};
	msr::CallbackEventSink healthySink{[&](const msr::StreamEvent) {}};
	const std::vector<msr::SubscriptionRoute> dualRoutes{{.sink = &throwingSink, .streamId = streamId},
														 {.sink = &healthySink, .streamId = streamId}};
	router.SetSubscriptionRoutes(dualRoutes);

	REQUIRE_THROWS_AS(router.OnEvent(MakeEvent(streamId)), std::runtime_error);

	std::atomic<bool> reconfigured{false};
	std::thread reconfig([&] { router.ReconfigureProviders([&] { reconfigured.store(true); }); });
	reconfig.join();
	REQUIRE(reconfigured.load());
}

TEST_CASE("CoordinatorRouterSink concurrent route mutation and dispatch", "[unit][ci][coordinator_router_sink]")
{
	msr::CoordinatorRouterSink router;
	const msr::StreamId streamId{20};
	std::atomic<std::size_t> deliveries{0};
	msr::CallbackEventSink sink{[&](const msr::StreamEvent) { deliveries.fetch_add(1, std::memory_order_relaxed); }};

	std::atomic<bool> stop{false};
	std::thread mutator([&] {
		while (!stop.load(std::memory_order_relaxed)) {
			const std::vector<msr::SubscriptionRoute> routes{{.sink = &sink, .streamId = streamId}};
			router.SetSubscriptionRoutes(routes);
			const std::vector<msr::SubscriptionRoute> emptyRoutes;
			router.SetSubscriptionRoutes(emptyRoutes);
		}
	});

	std::vector<std::thread> dispatchers;
	for (int t = 0; t < 4; ++t) {
		dispatchers.emplace_back([&] {
			for (int i = 0; i < 60; ++i) {
				router.OnEvent(MakeEvent(streamId));
			}
		});
	}
	for (std::thread& thread : dispatchers) {
		thread.join();
	}
	stop.store(true);
	mutator.join();
}

TEST_CASE("CoordinatorRouterSink overlapping primary dispatches are admitted concurrently",
		  "[unit][ci][coordinator_router_sink]")
{
	msr::CoordinatorRouterSink router;
	const msr::StreamId streamId{8};
	std::atomic<int> concurrentDepth{0};
	std::atomic<int> maxDepth{0};
	std::latch bothInside{2};
	std::latch releaseBoth{1};

	msr::CallbackEventSink sink{[&](const msr::StreamEvent) {
		const int depth = concurrentDepth.fetch_add(1, std::memory_order_relaxed) + 1;
		int observedMax = maxDepth.load(std::memory_order_relaxed);
		while (depth > observedMax && !maxDepth.compare_exchange_weak(observedMax, depth)) {
		}
		bothInside.count_down();
		releaseBoth.wait();
		concurrentDepth.fetch_sub(1, std::memory_order_relaxed);
	}};
	const std::vector<msr::SubscriptionRoute> routes{{.sink = &sink, .streamId = streamId}};
	router.SetSubscriptionRoutes(routes);

	std::thread first([&] { router.OnEvent(MakeEvent(streamId)); });
	std::thread second([&] { router.OnEvent(MakeEvent(streamId)); });
	bothInside.wait();
	releaseBoth.count_down();
	first.join();
	second.join();

	REQUIRE(maxDepth.load() >= 2);
}

TEST_CASE("CoordinatorRouterSink ReconfigureProviders drains active dispatch", "[unit][ci][coordinator_router_sink]")
{
	msr::CoordinatorRouterSink router;
	std::latch callbackEntered{1};
	std::latch releaseCallback{1};
	msr::CallbackEventSink sink{[&](msr::StreamEvent) {
		callbackEntered.count_down();
		releaseCallback.wait();
	}};
	const msr::StreamId streamId{1};
	const std::vector<msr::SubscriptionRoute> routes{{.sink = &sink, .streamId = streamId}};
	router.SetSubscriptionRoutes(routes);

	std::thread dispatch(
		[&] { router.OnEvent(msr::StreamEvent{.eventId = msr::EventId{1}, .streamId = streamId, .value = 1.0}); });
	callbackEntered.wait();

	auto reconfiguration = std::async(std::launch::async, [&] { router.ReconfigureProviders([] {}); });
	const std::future_status blockedStatus = reconfiguration.wait_for(std::chrono::milliseconds(10));
	releaseCallback.count_down();
	dispatch.join();
	reconfiguration.get();

	REQUIRE(blockedStatus == std::future_status::timeout);
}

TEST_CASE("CoordinatorRouterSink fan-out uses routes captured at dispatch entry", "[unit][ci][coordinator_router_sink]")
{
	msr::CoordinatorRouterSink router;
	const msr::StreamId streamId{12};
	std::latch inFirstSubscriber{1};
	std::latch releaseFirstSubscriber{1};
	std::atomic<bool> holdFirstDispatchOpen{true};
	std::atomic<std::size_t> firstDeliveries{0};
	std::atomic<std::size_t> secondDeliveries{0};
	msr::CallbackEventSink firstSink{[&](const msr::StreamEvent) {
		firstDeliveries.fetch_add(1, std::memory_order_relaxed);
		if (!holdFirstDispatchOpen.load(std::memory_order_acquire)) {
			return;
		}
		inFirstSubscriber.count_down();
		releaseFirstSubscriber.wait();
	}};
	msr::CallbackEventSink secondSink{
		[&](const msr::StreamEvent) { secondDeliveries.fetch_add(1, std::memory_order_relaxed); }};
	const std::vector<msr::SubscriptionRoute> initialRoutes{{.sink = &firstSink, .streamId = streamId}};
	router.SetSubscriptionRoutes(initialRoutes);

	std::thread dispatch([&] { router.OnEvent(MakeEvent(streamId)); });
	inFirstSubscriber.wait();

	auto routeUpdate = std::async(std::launch::async, [&] {
		const std::vector<msr::SubscriptionRoute> expandedRoutes{{.sink = &firstSink, .streamId = streamId},
																 {.sink = &secondSink, .streamId = streamId}};
		router.SetSubscriptionRoutes(expandedRoutes);
	});
	const std::future_status blocked = routeUpdate.wait_for(std::chrono::milliseconds(20));
	releaseFirstSubscriber.count_down();
	dispatch.join();
	routeUpdate.get();
	holdFirstDispatchOpen.store(false);

	REQUIRE(blocked == std::future_status::timeout);
	REQUIRE(firstDeliveries.load() == 1);
	REQUIRE(secondDeliveries.load() == 0);

	router.OnEvent(MakeEvent(streamId));
	REQUIRE(firstDeliveries.load() == 2);
	REQUIRE(secondDeliveries.load() == 1);
}

TEST_CASE("CoordinatorRouterSink nested derived uses per-thread route snapshots under concurrent primary dispatch",
		  "[unit][ci][coordinator_router_sink]")
{
	msr::CoordinatorRouterSink router;
	const msr::StreamId streamA{21};
	const msr::StreamId streamB{22};
	std::atomic<std::size_t> deliveriesA{0};
	std::atomic<std::size_t> deliveriesB{0};
	msr::CallbackEventSink sinkA{[&](const msr::StreamEvent event) {
		if (event.streamId == streamA && std::holds_alternative<double>(event.value) &&
			std::get<double>(event.value) == 99.0) {
			deliveriesA.fetch_add(1, std::memory_order_relaxed);
		}
	}};
	msr::CallbackEventSink sinkB{[&](const msr::StreamEvent event) {
		if (event.streamId == streamB && std::holds_alternative<double>(event.value) &&
			std::get<double>(event.value) == 99.0) {
			deliveriesB.fetch_add(1, std::memory_order_relaxed);
		}
	}};
	const std::vector<msr::SubscriptionRoute> routes{{.sink = &sinkA, .streamId = streamA},
													 {.sink = &sinkB, .streamId = streamB}};
	router.SetSubscriptionRoutes(routes);

	class NestedEmitter final : public msr::IEventSink
	{
	public:
		explicit NestedEmitter(msr::CoordinatorRouterSink& router)
			: router_(router)
		{}

		void OnEvent(const msr::StreamEvent& event) override
		{
			router_.DispatchFromDerived(MakeEvent(event.streamId, 99.0));
		}
	private:
		msr::CoordinatorRouterSink& router_;
	};

	NestedEmitter nestedDerived{router};
	msr::IEventSink* nestedDerivedPtr = &nestedDerived;
	const std::vector<msr::IEventSink*> derivedSinks{nestedDerivedPtr};
	router.SetDerivedPreSinks(derivedSinks);

	std::barrier start{3};
	std::thread first([&] {
		start.arrive_and_wait();
		for (int i = 0; i < 25; ++i) {
			router.OnEvent(MakeEvent(streamA, static_cast<double>(i)));
		}
	});
	std::thread second([&] {
		start.arrive_and_wait();
		for (int i = 0; i < 25; ++i) {
			router.OnEvent(MakeEvent(streamB, static_cast<double>(i)));
		}
	});
	start.arrive_and_wait();
	first.join();
	second.join();

	REQUIRE(deliveriesA.load() == 25);
	REQUIRE(deliveriesB.load() == 25);
}

TEST_CASE("CoordinatorRouterSink DispatchFromDerived without active primary dispatch is a no-op",
		  "[unit][ci][coordinator_router_sink]")
{
	msr::CoordinatorRouterSink router;
	const msr::StreamId streamId{31};
	std::atomic<std::size_t> deliveries{0};
	msr::CallbackEventSink sink{[&](const msr::StreamEvent) { deliveries.fetch_add(1, std::memory_order_relaxed); }};
	const std::vector<msr::SubscriptionRoute> routes{{.sink = &sink, .streamId = streamId}};
	router.SetSubscriptionRoutes(routes);

	router.DispatchFromDerived(MakeEvent(streamId));

	REQUIRE(deliveries.load() == 0);
}

TEST_CASE("CoordinatorDerivedRouterSink forwards nested derived output during primary dispatch",
		  "[unit][ci][coordinator_router_sink]")
{
	msr::CoordinatorRouterSink router;
	msr::CoordinatorDerivedRouterSink derivedAdapter{router};
	const msr::StreamId streamId{44};
	std::atomic<std::size_t> derivedDeliveries{0};
	std::atomic<std::size_t> subscriberDeliveries{0};

	class AdapterNestedDerived final : public msr::IEventSink
	{
	public:
		AdapterNestedDerived(msr::IEventSink& derivedAdapter, msr::StreamId streamId,
							 std::atomic<std::size_t>& derivedOut)
			: derivedAdapter_(derivedAdapter)
			, streamId_(streamId)
			, derivedOut_(derivedOut)
		{}

		void OnEvent(const msr::StreamEvent&) override
		{
			derivedOut_.fetch_add(1, std::memory_order_relaxed);
			derivedAdapter_.OnEvent(MakeEvent(streamId_, 7.0));
		}
	private:
		msr::IEventSink& derivedAdapter_;
		msr::StreamId streamId_;
		std::atomic<std::size_t>& derivedOut_;
	};

	AdapterNestedDerived nested{derivedAdapter, streamId, derivedDeliveries};
	msr::CallbackEventSink subscriber{[&](const msr::StreamEvent event) {
		if (std::holds_alternative<double>(event.value) && std::get<double>(event.value) == 7.0) {
			subscriberDeliveries.fetch_add(1, std::memory_order_relaxed);
		}
	}};
	msr::IEventSink* nestedPtr = &nested;
	const std::vector<msr::IEventSink*> derivedSinks{nestedPtr};
	router.SetDerivedPreSinks(derivedSinks);
	const std::vector<msr::SubscriptionRoute> routes{{.sink = &subscriber, .streamId = streamId}};
	router.SetSubscriptionRoutes(routes);

	router.OnEvent(MakeEvent(streamId));

	REQUIRE(derivedDeliveries.load() == 1);
	REQUIRE(subscriberDeliveries.load() == 1);
}

TEST_CASE("CoordinatorRouterSink SetDerivedPreSinks blocks until primary dispatch finishes",
		  "[unit][ci][coordinator_router_sink]")
{
	msr::CoordinatorRouterSink router;
	std::latch inSubscriber{1};
	std::latch releaseSubscriber{1};
	const msr::StreamId streamId{55};
	msr::CallbackEventSink sink{[&](const msr::StreamEvent) {
		inSubscriber.count_down();
		releaseSubscriber.wait();
	}};
	const std::vector<msr::SubscriptionRoute> routes{{.sink = &sink, .streamId = streamId}};
	router.SetSubscriptionRoutes(routes);

	std::thread dispatch([&] { router.OnEvent(MakeEvent(streamId)); });
	inSubscriber.wait();

	auto derivedUpdate = std::async(std::launch::async, [&] {
		const std::vector<msr::IEventSink*> emptyDerived;
		router.SetDerivedPreSinks(emptyDerived);
	});
	const std::future_status blocked = derivedUpdate.wait_for(std::chrono::milliseconds(20));
	releaseSubscriber.count_down();
	dispatch.join();
	derivedUpdate.get();

	REQUIRE(blocked == std::future_status::timeout);
}
