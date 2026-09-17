// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Measurement/StreamPollSchedule.h>
#include <StreamPollPresets.h>

#include <catch2/catch_test_macros.hpp>

namespace msr = pmon::lin::msr;
namespace pcom = pmon::lin::pcom;

TEST_CASE("ResolveLoadoutPollPeriodNs follows catalog poll schedule", "[unit][ci][measurement]")
{
	REQUIRE(msr::ResolveLoadoutPollPeriodNs(pcom::poll::kPolledTelemetry) == pcom::poll::kTelemetryPollDefaultPeriodNs);
	REQUIRE(msr::ResolveLoadoutPollPeriodNs(pcom::poll::kEpochSecondPolled) == 1'000'000'000ULL);
	REQUIRE_FALSE(msr::ResolveLoadoutPollPeriodNs(pcom::poll::kEventDriven).has_value());
	REQUIRE_FALSE(msr::ResolveLoadoutPollPeriodNs(pcom::poll::kStatic).has_value());
}

TEST_CASE("StreamUsesSubscriptionPoll matches poll mode", "[unit][ci][measurement]")
{
	REQUIRE(msr::StreamUsesSubscriptionPoll(pcom::poll::kPolledTelemetry));
	REQUIRE_FALSE(msr::StreamUsesSubscriptionPoll(pcom::poll::kEventDriven));
}

TEST_CASE("ClampSubscriptionPollPeriodNs clamps polled streams to catalog bounds", "[unit][ci][measurement]")
{
	const msr::StreamPollSchedule schedule = pcom::poll::kPolledTelemetry;
	REQUIRE(msr::ClampSubscriptionPollPeriodNs("#x", schedule, pcom::poll::kTelemetryPollDefaultPeriodNs) ==
			pcom::poll::kTelemetryPollDefaultPeriodNs);
	REQUIRE(msr::ClampSubscriptionPollPeriodNs("#x", schedule, 1'000'000ULL) == pcom::poll::kTelemetryPollMinPeriodNs);
	REQUIRE(msr::ClampSubscriptionPollPeriodNs("#x", schedule, 2'000'000'000ULL) ==
			pcom::poll::kTelemetryPollMaxPeriodNs);
}

TEST_CASE("ClampSubscriptionPollPeriodNs ignores period for non-polled streams", "[unit][ci][measurement]")
{
	REQUIRE_FALSE(msr::ClampSubscriptionPollPeriodNs("#x", pcom::poll::kEventDriven, 100'000'000ULL).has_value());
}
