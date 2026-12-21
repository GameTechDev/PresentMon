// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "InjectionEnvironment.h"

#include <InjectedFramework/FrameworkEnvironment.h>

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

namespace inj = pmon::lin::ses::inj;
namespace ifr = pmon::lin::ifr;
using Mode = ifr::EnvironmentEdit::Mode;

namespace {
/// Sets an inherited variable for the current test process; names are unique to this file.
void SetInherited_(const std::string& name, const std::string& value)
{
	(void)::setenv(name.c_str(), value.c_str(), 1);
}

/// Removes an inherited variable so the test starts from an unset list.
void ClearInherited_(const std::string& name) { (void)::unsetenv(name.c_str()); }

/// Prepend edit for `name`, with `value` as the single entry placed first.
[[nodiscard]] ifr::EnvironmentEdit Prepend_(const std::string& name, const std::string& value)
{
	return ifr::EnvironmentEdit{.name = name, .value = value, .mode = Mode::PrependPath};
}

/// Set edit that replaces `name` with `value`.
[[nodiscard]] ifr::EnvironmentEdit Set_(const std::string& name, const std::string& value)
{
	return ifr::EnvironmentEdit{.name = name, .value = value, .mode = Mode::Set};
}
} // namespace

TEST_CASE("EnvironmentBuilder prepends onto the inherited list once and removes duplicates",
		  "[unit][ci][injection_environment]")
{
	const std::string name = "PMON_TEST_INJ_ENV_INHERITED";
	SetInherited_(name, "/inherited/a:/required:/inherited/b");

	inj::EnvironmentBuilder builder;
	builder.Apply({Prepend_(name, "/required")});

	REQUIRE(builder.Entries() == std::vector<std::string>{name + "=/required:/inherited/a:/inherited/b"});
	ClearInherited_(name);
}

TEST_CASE("EnvironmentBuilder starts an unset list with the edit alone", "[unit][ci][injection_environment]")
{
	const std::string name = "PMON_TEST_INJ_ENV_UNSET";
	ClearInherited_(name);

	inj::EnvironmentBuilder builder;
	builder.Apply({Prepend_(name, "/only")});

	REQUIRE(builder.Entries() == std::vector<std::string>{name + "=/only"});
}

TEST_CASE("EnvironmentBuilder composes later list edits in front of earlier ones", "[unit][ci][injection_environment]")
{
	const std::string name = "PMON_TEST_INJ_ENV_TWO_METHODS";
	ClearInherited_(name);

	// Two injection methods that both prepend to one variable must keep both entries, newest first.
	inj::EnvironmentBuilder builder;
	builder.Apply({Prepend_(name, "/vulkan")});
	builder.Apply({Prepend_(name, "/opengl")});

	REQUIRE(builder.Entries() == std::vector<std::string>{name + "=/opengl:/vulkan"});
}

TEST_CASE("EnvironmentBuilder Set replaces the inherited value and ignores it", "[unit][ci][injection_environment]")
{
	const std::string name = "PMON_TEST_INJ_ENV_SET";
	SetInherited_(name, "inherited");

	inj::EnvironmentBuilder builder;
	builder.Apply({Set_(name, "replaced")});

	REQUIRE(builder.Entries() == std::vector<std::string>{name + "=replaced"});
	ClearInherited_(name);
}

TEST_CASE("EnvironmentBuilder prepends onto a value set earlier in the same builder",
		  "[unit][ci][injection_environment]")
{
	const std::string name = "PMON_TEST_INJ_ENV_SET_THEN_PREPEND";
	ClearInherited_(name);

	inj::EnvironmentBuilder builder;
	builder.Apply({Set_(name, "base")});
	builder.Apply({Prepend_(name, "/p")});

	REQUIRE(builder.Entries() == std::vector<std::string>{name + "=/p:base"});
}

TEST_CASE("EnvironmentBuilder lists variables in first-touch order", "[unit][ci][injection_environment]")
{
	const std::string first = "PMON_TEST_INJ_ENV_ORDER_B";
	const std::string second = "PMON_TEST_INJ_ENV_ORDER_A";
	ClearInherited_(first);
	ClearInherited_(second);

	inj::EnvironmentBuilder builder;
	builder.Apply({Set_(first, "1"), Set_(second, "2"), Set_(first, "3")});

	REQUIRE(builder.Entries() == std::vector<std::string>{first + "=3", second + "=2"});
}

TEST_CASE("FrameworkLogEdits is empty when logging is absent or off", "[unit][ci][injection_environment]")
{
	REQUIRE(inj::FrameworkLogEdits(std::nullopt).empty());

	const pmon::lin::ses::ChildFrameworkLogOptions off{.destination = "off", .level = "info", .format = "text"};
	REQUIRE(inj::FrameworkLogEdits(off).empty());
}

TEST_CASE("FrameworkLogEdits names destination, level and format for a file sink", "[unit][ci][injection_environment]")
{
	const pmon::lin::ses::ChildFrameworkLogOptions file{
		.destination = "/tmp/pmon_framework.log", .level = "debug", .format = "jsonl"};
	const std::vector<ifr::EnvironmentEdit> edits = inj::FrameworkLogEdits(file);

	REQUIRE(edits.size() == 3);
	REQUIRE(edits[0].name == ifr::kPmonFrameworkLogEnv);
	REQUIRE(edits[0].value == "/tmp/pmon_framework.log");
	REQUIRE(edits[1].name == ifr::kPmonFrameworkLogLevelEnv);
	REQUIRE(edits[1].value == "debug");
	REQUIRE(edits[2].name == ifr::kPmonFrameworkLogFormatEnv);
	REQUIRE(edits[2].value == "jsonl");
	for (const ifr::EnvironmentEdit& edit : edits) {
		REQUIRE(edit.mode == Mode::Set);
	}
}

TEST_CASE("FrameworkLogEdits omits the format when it is empty", "[unit][ci][injection_environment]")
{
	const pmon::lin::ses::ChildFrameworkLogOptions noFormat{
		.destination = "/tmp/pmon_framework.log", .level = "warn", .format = ""};
	const std::vector<ifr::EnvironmentEdit> edits = inj::FrameworkLogEdits(noFormat);

	REQUIRE(edits.size() == 2);
	for (const ifr::EnvironmentEdit& edit : edits) {
		REQUIRE(edit.name != ifr::kPmonFrameworkLogFormatEnv);
	}
}
