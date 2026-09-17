// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <CommonUtilities/ReadFileToString.h>

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <string>

namespace fs = std::filesystem;
namespace util = pmon::lin::util;

TEST_CASE("ReadFileToString returns file contents", "[unit][ci][util]")
{
	const fs::path path = fs::temp_directory_path() / "pmon_read_file_test.txt";
	{
		std::ofstream out(path);
		out << "line1\nline2";
	}
	const std::string text = util::ReadFileToString(path.string());
	REQUIRE(text == "line1\nline2");
	fs::remove(path);
}

TEST_CASE("ReadFileToString returns empty for missing path", "[unit][ci][util]")
{
	REQUIRE(util::ReadFileToString("/nonexistent/pmon_read_file_test_404").empty());
}
