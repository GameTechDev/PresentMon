// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <catch2/catch_test_macros.hpp>

#include "SessionHotkeyListener.h"

#include <linux/input-event-codes.h>

namespace ses = pmon::lin::ses;
using Binding = ses::SessionHotkeyListener::Binding;

TEST_CASE("capture hotkey binding default", "[unit][ci]")
{
	const auto binding = Binding::Default();
	REQUIRE(binding.keyCode == KEY_C);
	REQUIRE((binding.requiredModifiers & Binding::kModCtrl) != 0);
	REQUIRE((binding.requiredModifiers & Binding::kModShift) != 0);
}

TEST_CASE("capture hotkey binding parses combo", "[unit][ci]")
{
	const auto binding = Binding::Parse("ctrl+shift+f12");
	REQUIRE(binding);
	REQUIRE(binding->keyCode == KEY_F1 + 11);
	REQUIRE((binding->requiredModifiers & Binding::kModCtrl) != 0);
	REQUIRE((binding->requiredModifiers & Binding::kModShift) != 0);
}

TEST_CASE("capture hotkey binding parses default letter chord", "[unit][ci]")
{
	const auto binding = Binding::Parse("ctrl+shift+c");
	REQUIRE(binding);
	REQUIRE(binding->keyCode == KEY_C);
	REQUIRE((binding->requiredModifiers & Binding::kModCtrl) != 0);
	REQUIRE((binding->requiredModifiers & Binding::kModShift) != 0);
}

TEST_CASE("capture hotkey binding parses digit key", "[unit][ci]")
{
	const auto binding = Binding::Parse("ctrl+shift+5");
	REQUIRE(binding);
	REQUIRE(binding->keyCode == KEY_5);
}

TEST_CASE("capture hotkey binding rejects invalid combo", "[unit][ci]")
{
	REQUIRE_FALSE(Binding::Parse(""));
	REQUIRE_FALSE(Binding::Parse("ctrl+shift"));
	REQUIRE_FALSE(Binding::Parse("c"));
	REQUIRE_FALSE(Binding::Parse("ctrl+shift+c+d"));
}
