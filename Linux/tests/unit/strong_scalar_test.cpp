// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <CommonUtilities/StrongScalar.h>

#include <catch2/catch_test_macros.hpp>

#include <unordered_set>

namespace util = pmon::lin::util;

namespace {
PMON_NULLABLE_STRONG_SCALAR(TestTagId, int, -1)
PMON_STRONG_SCALAR(TestCounter, std::uint32_t)
} // namespace

namespace std {
PMON_STRONG_SCALAR_HASHER(TestTagId)
} // namespace std

TEST_CASE("NullableStrongScalar is unset at null sentinel", "[unit][ci][common]")
{
	const TestTagId unset{};
	REQUIRE_FALSE(static_cast<bool>(unset));
	REQUIRE(unset.value == -1);
	REQUIRE(unset == TestTagId{-1});
}

TEST_CASE("NullableStrongScalar compares and orders like strong scalar", "[unit][ci][common]")
{
	REQUIRE(TestTagId{3} == TestTagId{3});
	REQUIRE(TestTagId{2} < TestTagId{5});
}

TEST_CASE("NullableStrongScalar hashes for unordered containers", "[unit][ci][common]")
{
	std::unordered_set<TestTagId> ids{TestTagId{7}, TestTagId{9}, TestTagId{-1}};
	REQUIRE(ids.contains(TestTagId{7}));
	REQUIRE(ids.contains(TestTagId{-1}));
}

TEST_CASE("StrongScalar has spaceship and hash", "[unit][ci][common]")
{
	std::unordered_set<TestCounter, util::StrongScalarHash<TestCounter>> counters{TestCounter{1}, TestCounter{2}};
	REQUIRE(counters.size() == 2);
	REQUIRE(TestCounter{1} < TestCounter{2});
}
