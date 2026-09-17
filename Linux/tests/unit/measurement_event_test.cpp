// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Measurement/StreamEvent.h>
#include "MeasurementInternalIds.h"
#include "StreamEventIds.h"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <barrier>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_set>
#include <utility>
#include <vector>

namespace msr = pmon::lin::msr;

TEST_CASE("StreamPayloadAsDouble converts numeric variant members", "[unit][ci][measurement]")
{
	REQUIRE(msr::StreamPayloadAsDouble(msr::StreamPayload{std::in_place_type<double>, 3.5}) == 3.5);
	REQUIRE(msr::StreamPayloadAsDouble(msr::StreamPayload{std::in_place_type<std::uint64_t>, 100}) == 100.0);
	REQUIRE(msr::StreamPayloadAsDouble(msr::StreamPayload{std::in_place_type<std::uint32_t>, 7U}) == 7.0);
	REQUIRE(msr::StreamPayloadAsDouble(msr::StreamPayload{std::in_place_type<std::int32_t>, -2}) == -2.0);
	REQUIRE_FALSE(msr::StreamPayloadAsDouble(msr::StreamPayload{std::in_place_type<std::string>, "x"}).has_value());
}

TEST_CASE("Stream event ids are process-monotonic", "[unit][ci][measurement]")
{
	const msr::EventId first = msr::AllocateStreamEventId();
	const msr::EventId second = msr::AllocateStreamEventId();
	REQUIRE(second.value == first.value + 1);
}

TEST_CASE("Group and activity ids are process-monotonic", "[unit][ci][measurement]")
{
	const msr::GroupId firstGroup = msr::AllocateGroupId();
	const msr::GroupId secondGroup = msr::AllocateGroupId();
	REQUIRE(secondGroup.value == firstGroup.value + 1);

	const msr::ActivityId firstActivity = msr::AllocateActivityId();
	const msr::ActivityId secondActivity = msr::AllocateActivityId();
	REQUIRE(secondActivity.value == firstActivity.value + 1);
}

TEST_CASE("StreamId and ProviderDeviceId are distinct strong types", "[unit][ci][measurement]")
{
	const msr::ProviderDeviceId provider{7};
	const msr::StreamId stream{7};
	REQUIRE(provider.value == stream.value);
}

namespace {
template <typename Id, Id (*Allocate)()>
void StressUniqueIdsUnderContention(const char* contextTag)
{
	std::mutex idsMutex;
	std::unordered_set<std::uint32_t> ids;
	std::atomic<int> duplicateCount{0};

	constexpr int kThreads = 10;
	constexpr int kAllocsPerThread = 2000;
	std::barrier start{kThreads + 1};
	std::vector<std::thread> threads;
	for (int t = 0; t < kThreads; ++t) {
		threads.emplace_back([&] {
			start.arrive_and_wait();
			for (int i = 0; i < kAllocsPerThread; ++i) {
				const std::uint32_t value = Allocate().value;
				std::lock_guard lock(idsMutex);
				if (!ids.insert(value).second) {
					duplicateCount.fetch_add(1, std::memory_order_relaxed);
				}
			}
		});
	}
	start.arrive_and_wait();
	for (std::thread& thread : threads) {
		thread.join();
	}

	INFO(contextTag);
	REQUIRE(duplicateCount.load() == 0);
	REQUIRE(ids.size() == static_cast<std::size_t>(kThreads * kAllocsPerThread));
}
} // namespace

TEST_CASE("Stream event id allocation is unique under contention", "[unit][ci][measurement]")
{
	StressUniqueIdsUnderContention<msr::EventId, msr::AllocateStreamEventId>("event ids");
}

TEST_CASE("Group id allocation is unique under contention", "[unit][ci][measurement]")
{
	StressUniqueIdsUnderContention<msr::GroupId, msr::AllocateGroupId>("group ids");
}

TEST_CASE("Activity id allocation is unique under contention", "[unit][ci][measurement]")
{
	StressUniqueIdsUnderContention<msr::ActivityId, msr::AllocateActivityId>("activity ids");
}
