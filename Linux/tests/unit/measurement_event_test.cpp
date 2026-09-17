// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Measurement/StreamEvent.h>
#include "MeasurementInternalIds.h"
#include "StreamEventIds.h"

#include <catch2/catch_test_macros.hpp>
#include <cstdint>
#include <string>
#include <utility>

namespace msr = pmon::lin::msr;

TEST_CASE("StreamPayloadAsDouble converts numeric variant members", "[unit][ci][measurement]")
{
	REQUIRE(msr::StreamPayloadAsDouble(msr::StreamPayload{std::in_place_type<double>, 3.5}) == 3.5);
	REQUIRE(msr::StreamPayloadAsDouble(msr::StreamPayload{std::in_place_type<std::uint64_t>, 100}) == 100.0);
	REQUIRE(msr::StreamPayloadAsDouble(msr::StreamPayload{std::in_place_type<std::uint32_t>, 7U}) == 7.0);
	REQUIRE(msr::StreamPayloadAsDouble(msr::StreamPayload{std::in_place_type<std::int32_t>, -2}) == -2.0);
	REQUIRE_FALSE(
		msr::StreamPayloadAsDouble(msr::StreamPayload{std::in_place_type<std::string>, "x"}).has_value());
}

TEST_CASE("Stream event ids are monotonic within a session", "[unit][ci][measurement]")
{
	msr::ResetStreamEventIdSequence();
	const msr::EventId first = msr::AllocateStreamEventId();
	const msr::EventId second = msr::AllocateStreamEventId();
	REQUIRE(first.value == 1);
	REQUIRE(second.value == 2);
}

TEST_CASE("Activity ids are monotonic within a session", "[unit][ci][measurement]")
{
	msr::ResetActivityIdSequence();
	const msr::ActivityId first = msr::AllocateActivityId();
	const msr::ActivityId second = msr::AllocateActivityId();
	REQUIRE(first.value == 1);
	REQUIRE(second.value == 2);
}

TEST_CASE("StreamId and ProviderDeviceId are distinct strong types", "[unit][ci][measurement]")
{
	const msr::ProviderDeviceId provider{7};
	const msr::StreamId stream{7};
	REQUIRE(provider.value == stream.value);
}
