// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "Parse.h"

#include <catch2/catch_test_macros.hpp>

#include <string>

namespace pcom = pmon::lin::pcom;

TEST_CASE("proc stat parser reads aggregate cpu line", "[unit][ci][telemetry]")
{
	const std::string stat = "cpu  100 200 300 400 500 600 700 800\n"
							 "cpu0 1 2 3 4 5 6 7 8\n";
	const auto jiffies = pcom::ParseProcStatAggregateCpu(stat);
	REQUIRE(jiffies.has_value());
	REQUIRE(jiffies->user == 100);
	REQUIRE(jiffies->idle == 400);
}

TEST_CASE("meminfo parser reads total and available", "[unit][ci][telemetry]")
{
	const std::string meminfo = "MemTotal:       16384000 kB\n"
								"MemAvailable:    8192000 kB\n"
								"SwapTotal:       2097152 kB\n"
								"SwapFree:        2097152 kB\n";
	REQUIRE(pcom::ParseMeminfoKbValue(meminfo, "MemTotal") == 16384000);
	REQUIRE(pcom::ParseMeminfoKbValue(meminfo, "MemAvailable") == 8192000);
	REQUIRE(pcom::ParseMeminfoKbValue(meminfo, "SwapTotal") == 2097152);
}

TEST_CASE("proc status parser reads vm rss", "[unit][ci][telemetry]")
{
	const std::string status = "Name:\tGravityMark\nVmRSS:\t123456 kB\n";
	REQUIRE(pcom::ParseProcStatusVmRssKb(status) == 123456);
}

TEST_CASE("cpuinfo parser averages cpu mhz", "[unit][ci][telemetry]")
{
	const std::string cpuinfo = "cpu MHz\t\t: 3200.000\n"
								"cpu MHz\t\t: 3300.000\n";
	const auto avg = pcom::ParseCpuinfoAvgMhz(cpuinfo);
	REQUIRE(avg.has_value());
	REQUIRE(*avg == 3250.0);
}

TEST_CASE("fdinfo memory parser handles mib suffix", "[unit][ci][telemetry]")
{
	REQUIRE(pcom::ParseFdinfoMemoryBytes(" 128 MiB") == 128ULL * 1024 * 1024);
	REQUIRE(pcom::ParseFdinfoMemoryBytes("1024 KiB") == 1024ULL * 1024);
	REQUIRE(pcom::ParseFdinfoMemoryBytes("2 kB") == 2048);
	REQUIRE_FALSE(pcom::ParseFdinfoMemoryBytes("not-a-number").has_value());
}

TEST_CASE("ParseUint64Field parses trimmed integers", "[unit][ci][telemetry]")
{
	REQUIRE(pcom::ParseUint64Field("  42") == 42);
	REQUIRE_FALSE(pcom::ParseUint64Field("abc").has_value());
}

TEST_CASE("proc stat parser rejects malformed content", "[unit][ci][telemetry]")
{
	REQUIRE_FALSE(pcom::ParseProcStatAggregateCpu("cpu0 1 2 3\n").has_value());
	REQUIRE_FALSE(pcom::ParseMeminfoKbValue("Other: 1 kB\n", "MemTotal").has_value());
}
