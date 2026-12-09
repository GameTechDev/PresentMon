// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <PresentBench2/IntervalWaiter.h>

#include <catch2/catch_test_macros.hpp>

TEST_CASE("presentbench2 pacing preserves cadence after one missed deadline", "[unit][ci][presentbench2]")
{
	namespace pb2 = pmon::lin::pb2;
	constexpr int64_t intervalNs = 10;
	constexpr int64_t previousDeadlineNs = 20;

	REQUIRE(pb2::AdvanceIntervalDeadline(previousDeadlineNs, 32, intervalNs) == 30);
}

TEST_CASE("presentbench2 pacing resets after the following deadline passes", "[unit][ci][presentbench2]")
{
	namespace pb2 = pmon::lin::pb2;
	constexpr int64_t intervalNs = 10;
	constexpr int64_t previousDeadlineNs = 20;

	REQUIRE(pb2::AdvanceIntervalDeadline(previousDeadlineNs, 40, intervalNs) == 40);
	REQUIRE(pb2::AdvanceIntervalDeadline(previousDeadlineNs, 41, intervalNs) == 41);
}

TEST_CASE("presentbench2 pacing retains a future deadline", "[unit][ci][presentbench2]")
{
	namespace pb2 = pmon::lin::pb2;
	constexpr int64_t intervalNs = 10;
	constexpr int64_t previousDeadlineNs = 20;

	REQUIRE(pb2::AdvanceIntervalDeadline(previousDeadlineNs, 25, intervalNs) == 30);
}
