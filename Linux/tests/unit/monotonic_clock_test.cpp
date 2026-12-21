// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <CommonUtilities/MonotonicClock.h>

#include <catch2/catch_test_macros.hpp>

namespace util = pmon::lin::util;

TEST_CASE("monotonic clock advances", "[unit][ci]")
{
	const auto t0 = util::MonotonicNowNs();
	const auto t1 = util::MonotonicNowNs();
	REQUIRE(t1 >= t0);
}
