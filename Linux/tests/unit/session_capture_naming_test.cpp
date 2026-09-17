// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "SessionCaptureNaming.h"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <string>

namespace ses = pmon::lin::ses;

TEST_CASE("ResolveSteamCaptureFileStem uses steam app name and timestamp", "[unit][ci][session]")
{
	ses::SteamCaptureNamingInput input{};
	input.steamAppName = "Counter-Strike 2";
	REQUIRE(ses::ResolveSteamCaptureFileStem(input, "20260813184631") == "Counter-Strike 2_20260813184631");
}

TEST_CASE("ResolveSteamCaptureFileStem falls back to steam prefix without app name", "[unit][ci][session]")
{
	ses::SteamCaptureNamingInput input{};
	REQUIRE(ses::ResolveSteamCaptureFileStem(input, "20260813184631") == "steam_20260813184631");
}

TEST_CASE("FormatCaptureTimestampYmdHms is fourteen digit local time", "[unit][ci][session]")
{
	using Clock = std::chrono::system_clock;
	const Clock::time_point fixed = Clock::from_time_t(1'700'000'000);
	const std::string formatted = ses::FormatCaptureTimestampYmdHms(fixed);
	REQUIRE(formatted.size() == 14);
	for (const char ch : formatted) {
		REQUIRE((ch >= '0' && ch <= '9'));
	}
}

TEST_CASE("ResolveSteamCaptureOutputBase places stem under outname directory", "[unit][ci][session]")
{
	ses::SteamCaptureNamingInput input{};
	input.steamAppName = "Game";
	const auto path = ses::ResolveSteamCaptureOutputBase("/tmp/out/prefix", input, "20260813184631");
	REQUIRE(path == "/tmp/out/Game_20260813184631");
}
