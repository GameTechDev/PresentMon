// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Session/SessionRun.h>

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <string>

namespace fs = std::filesystem;

namespace ses = pmon::lin::ses;

TEST_CASE("ResolveAbsoluteDirectory turns relative paths into absolute", "[unit][ci]")
{
	const fs::path cwd = fs::current_path();
	const std::string relative = "build";
	const auto absolute = ses::ResolveAbsoluteDirectory(relative);
	REQUIRE(!absolute.empty());
	REQUIRE(fs::path(absolute).is_absolute());
	REQUIRE(absolute.starts_with(cwd.string()));
}

TEST_CASE("ResolveDefaultLayerDirectory appends vklayer to executable directory", "[unit]")
{
	const std::string exeDir = ses::ResolveExecutableDirectory();
	if (exeDir.empty()) {
		SKIP("ResolveExecutableDirectory unavailable in this test harness");
	}
	const std::string layerDir = ses::ResolveDefaultLayerDirectory();
	REQUIRE(!layerDir.empty());
	REQUIRE((layerDir.ends_with("/vklayer") || layerDir.ends_with("\\vklayer")));
	REQUIRE(fs::path(layerDir).parent_path().string() == exeDir);
}

TEST_CASE("ResolveAbsoluteDirectory preserves absolute paths", "[unit][ci]")
{
	const fs::path tmp = fs::temp_directory_path() / "pmon_layer_abs_test";
	fs::create_directories(tmp);
	const auto absolute = ses::ResolveAbsoluteDirectory(tmp.string());
	REQUIRE(fs::path(absolute).is_absolute());
	REQUIRE(fs::equivalent(absolute, tmp));
	fs::remove_all(tmp);
}
