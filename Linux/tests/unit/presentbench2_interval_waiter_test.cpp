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

TEST_CASE("presentbench2 spike frame lengthens one interval and cadence continues from it", "[unit][ci][presentbench2]")
{
	namespace pb2 = pmon::lin::pb2;
	constexpr int64_t intervalNs = 10;
	constexpr int64_t extraNs = 20;
	constexpr int64_t previousDeadlineNs = 20;

	// Spike frame: the deadline moves out by the extension.
	const int64_t spikeDeadlineNs = pb2::NextPacingDeadlineNs(previousDeadlineNs, 25, intervalNs, extraNs);
	REQUIRE(spikeDeadlineNs == 50);
	// Frame after the spike: back on the 10 ns grid anchored at the spike deadline, no extension.
	REQUIRE(pb2::NextPacingDeadlineNs(spikeDeadlineNs, spikeDeadlineNs, intervalNs, 0) == 60);
}

TEST_CASE("presentbench2 spike schedule fires once per period", "[unit][ci][presentbench2]")
{
	namespace pb2 = pmon::lin::pb2;
	constexpr int64_t periodNs = 100;
	int64_t nextSpikeNs = 100;

	REQUIRE_FALSE(pb2::TakeDueSpike(50, periodNs, nextSpikeNs));
	REQUIRE(nextSpikeNs == 100);
	REQUIRE(pb2::TakeDueSpike(100, periodNs, nextSpikeNs));
	REQUIRE(nextSpikeNs == 200);
	REQUIRE_FALSE(pb2::TakeDueSpike(150, periodNs, nextSpikeNs));
	REQUIRE(pb2::TakeDueSpike(200, periodNs, nextSpikeNs));
	REQUIRE(nextSpikeNs == 300);
}

TEST_CASE("presentbench2 spike schedule skips boundaries missed during a stall", "[unit][ci][presentbench2]")
{
	namespace pb2 = pmon::lin::pb2;
	constexpr int64_t periodNs = 100;
	int64_t nextSpikeNs = 100;

	REQUIRE(pb2::TakeDueSpike(350, periodNs, nextSpikeNs));
	REQUIRE(nextSpikeNs == 400);
	REQUIRE_FALSE(pb2::TakeDueSpike(399, periodNs, nextSpikeNs));
}
