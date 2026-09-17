// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "PollSourceReadState.h"

#include <catch2/catch_test_macros.hpp>

namespace cap = pmon::lin::pcom;

TEST_CASE("PollSourceReadState logs absence at debug by default", "[unit][ci][telemetry]")
{
	cap::PollSourceReadState state{};
	cap::NotePollSourceReadFailure(state, "test: optional path missing");
	REQUIRE(state.absenceLogged);
	REQUIRE_FALSE(state.everSucceeded);
	REQUIRE_FALSE(state.brokenLogged);
}

TEST_CASE("PollSourceReadState escalates after established read breaks", "[unit][ci][telemetry]")
{
	cap::PollSourceReadState state{};
	cap::NotePollSourceReadSuccess(state);
	cap::NotePollSourceReadFailure(state, "test: read failed after success");
	REQUIRE(state.brokenLogged);
	cap::NotePollSourceReadFailure(state, "test: second failure suppressed");
}

TEST_CASE("PollSourceReadState resets on success after failure", "[unit][ci][telemetry]")
{
	cap::PollSourceReadState state{};
	cap::NotePollSourceReadSuccess(state);
	cap::NotePollSourceReadFailure(state, "test: transient break");
	REQUIRE(state.brokenLogged);
	cap::NotePollSourceReadSuccess(state);
	REQUIRE_FALSE(state.brokenLogged);
}
