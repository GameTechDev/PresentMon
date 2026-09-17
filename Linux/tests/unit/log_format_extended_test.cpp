// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <CommonUtilities/log/LogDestination.h>
#include <CommonUtilities/log/LogFormat.h>
#include <CommonUtilities/log/LogLevel.h>

#include <catch2/catch_test_macros.hpp>
#include <string>

namespace util = pmon::lin::util;

TEST_CASE("LevelLabel and LevelRank cover all levels", "[unit][ci][log]")
{
	using util::log::Level;
	REQUIRE(std::string(util::log::LevelLabel(Level::Trace)) == "trace");
	REQUIRE(std::string(util::log::LevelLabel(Level::Error)) == "error");
	REQUIRE(util::log::LevelRank(Level::Trace) < util::log::LevelRank(Level::Error));
}

TEST_CASE("FormatLogLine with ansi embeds color reset", "[unit][ci][log]")
{
	const std::string line = util::log::FormatLogLine(util::log::kPmvlTag, util::log::Level::Warn, "warned", true);
	REQUIRE(line.contains("\033["));
	REQUIRE(line.contains(util::log::kAnsiReset));
}

TEST_CASE("FormatLogLine colorizes PMON tag when ansiColors", "[unit][ci][log]")
{
	const std::string line = util::log::FormatLogLine(util::log::kPmonTag, util::log::Level::Info, "ready", true);
	REQUIRE(line.contains(util::log::kAnsiPmonTagColor));
	REQUIRE(line.contains("PMON"));
	REQUIRE(line.contains("info"));
}

TEST_CASE("ShouldUseAnsiColorsForFd rejects invalid fd", "[unit][ci][log]")
{
	REQUIRE_FALSE(util::log::ShouldUseAnsiColorsForFd(-1));
}

TEST_CASE("ParseLogDestination treats off and none as disabled", "[unit][ci][log]")
{
	REQUIRE(util::log::ParseLogDestination("off") == util::log::LogDestination::Disabled);
	REQUIRE(util::log::ParseLogDestination("NONE") == util::log::LogDestination::Disabled);
}
