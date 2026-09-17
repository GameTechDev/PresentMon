// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <CommonUtilities/StringUtil.h>

#include <catch2/catch_test_macros.hpp>

namespace util = pmon::lin::util;

TEST_CASE("EqualsIgnoreCase compares ASCII case-insensitively", "[unit][ci][util]")
{
	REQUIRE(util::EqualsIgnoreCase("stderr", "STDERR"));
	REQUIRE(util::EqualsIgnoreCase("Trace", "trace"));
	REQUIRE_FALSE(util::EqualsIgnoreCase("info", "warn"));
	REQUIRE_FALSE(util::EqualsIgnoreCase("abc", "abcd"));
}

TEST_CASE("Trim removes leading and trailing whitespace", "[unit][ci][util]")
{
	REQUIRE(util::Trim("  hello  ") == "hello");
	REQUIRE(util::Trim("\t\nvalue\r\n") == "value");
	REQUIRE(util::Trim("") == "");
	REQUIRE(util::Trim("   ") == "");
	REQUIRE(util::Trim("no-trim") == "no-trim");
}
