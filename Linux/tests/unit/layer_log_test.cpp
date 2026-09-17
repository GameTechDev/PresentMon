// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <CommonUtilities/log/LogDestination.h>
#include <CommonUtilities/log/LogFormat.h>
#include <CommonUtilities/log/LogLevel.h>

#include <catch2/catch_test_macros.hpp>
#include <cstddef>

namespace util = pmon::lin::util;

using util::log::LogDestination;
using util::log::LogDestinationDisabled;
using util::log::ParseLogDestination;

TEST_CASE("ParseLogDestination treats empty as disabled", "[unit][ci]")
{
	REQUIRE(ParseLogDestination("") == LogDestination::Disabled);
	REQUIRE(ParseLogDestination("stderr") == LogDestination::Stderr);
	REQUIRE(ParseLogDestination("STDERR") == LogDestination::Stderr);
	REQUIRE(ParseLogDestination("/tmp/pmon-layer.log") == LogDestination::File);
	REQUIRE(LogDestinationDisabled("off"));
	REQUIRE(LogDestinationDisabled("none"));
}

TEST_CASE("ParseLevel accepts known tokens", "[unit][ci]")
{
	REQUIRE(util::log::ParseLevel("trace") == util::log::Level::Trace);
	REQUIRE(util::log::ParseLevel("DEBUG") == util::log::Level::Debug);
	REQUIRE(util::log::ParseLevel("info") == util::log::Level::Info);
	REQUIRE(util::log::ParseLevel("warn") == util::log::Level::Warn);
	REQUIRE(util::log::ParseLevel("error") == util::log::Level::Error);
	REQUIRE(!util::log::ParseLevel(""));
	REQUIRE(!util::log::ParseLevel("verbose"));
}

TEST_CASE("AnsiColorForLevel returns sequences for each level", "[unit][ci]")
{
	REQUIRE(util::log::AnsiColorForLevel(util::log::Level::Info)[0] != '\0');
	REQUIRE(util::log::AnsiColorForLevel(util::log::Level::Error)[0] != '\0');
}

TEST_CASE("FormatLogLine matches shared console layout", "[unit][ci]")
{
	const std::string line = util::log::FormatLogLine(util::log::kPmvlTag, util::log::Level::Info, "hello", false);
	REQUIRE(line.contains("[PMVL]"));
	REQUIRE(line.contains("[info]"));
	REQUIRE(line.contains("hello"));
	REQUIRE(line.back() == '\n');
	const std::size_t close = line.find(']');
	REQUIRE(close != std::string::npos);
	const std::string embeddedTimestamp = line.substr(1, close - 1);
	REQUIRE(embeddedTimestamp.size() >= 23);
	REQUIRE(embeddedTimestamp[4] == '-');
	REQUIRE(embeddedTimestamp[10] == ' ');
	REQUIRE(embeddedTimestamp.contains('.'));
}

TEST_CASE("FormatLogLine colorizes PMVL tag and level when ansiColors", "[unit][ci]")
{
	const std::string line = util::log::FormatLogLine(util::log::kPmvlTag, util::log::Level::Warn, "x", true);
	REQUIRE(line.contains(util::log::kAnsiPmvlTagColor));
	REQUIRE(line.contains(util::log::AnsiColorForLevel(util::log::Level::Warn)));
	REQUIRE(line.contains("PMVL"));
	REQUIRE(line.contains("warn"));
}
