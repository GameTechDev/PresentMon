// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "SessionCaptureInternal.h"

#include <catch2/catch_test_macros.hpp>

#include <unistd.h>

namespace cap = pmon::lin::ses::cap;

TEST_CASE("KnownPresenterProcessExited is false without a reported pid", "[unit][ci][session]")
{
	REQUIRE_FALSE(cap::KnownPresenterProcessExited(std::nullopt));
	REQUIRE_FALSE(cap::KnownPresenterProcessExited(0));
	REQUIRE_FALSE(cap::KnownPresenterProcessExited(-1));
}

TEST_CASE("KnownPresenterProcessExited is false while the pid is alive", "[unit][ci][session]")
{
	REQUIRE_FALSE(cap::KnownPresenterProcessExited(static_cast<int>(getpid())));
}

TEST_CASE("KnownPresenterProcessExited is true for a stale pid", "[unit][ci][session]")
{
	REQUIRE(cap::KnownPresenterProcessExited(999999999));
}
