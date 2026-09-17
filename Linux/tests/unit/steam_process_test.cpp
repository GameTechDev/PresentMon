// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "SteamProcess.h"

#include <catch2/catch_test_macros.hpp>

TEST_CASE("IsSteamClientExePath recognizes steam binary basename", "[unit][ci][steam]")
{
	SECTION("posix paths")
	{
		REQUIRE(pmon::lin::ses::IsSteamClientExePath("/usr/games/steam"));
		REQUIRE(pmon::lin::ses::IsSteamClientExePath("/home/user/.local/share/Steam/ubuntu12_32/steam"));
		REQUIRE_FALSE(pmon::lin::ses::IsSteamClientExePath("/usr/bin/steamwebhelper"));
		REQUIRE_FALSE(pmon::lin::ses::IsSteamClientExePath(""));
	}
}
