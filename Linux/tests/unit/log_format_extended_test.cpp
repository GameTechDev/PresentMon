// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <CommonUtilities/diag/RecorderLogEvent.h>
#include <CommonUtilities/log/LogDestination.h>
#include <CommonUtilities/log/LogFormat.h>
#include <CommonUtilities/log/LogLevel.h>
#include <CommonUtilities/log/SpdlogInit.h>

#include <catch2/catch_test_macros.hpp>
#include <spdlog/sinks/null_sink.h>
#include <spdlog/spdlog.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <system_error>

#include <unistd.h>

namespace util = pmon::lin::util;
namespace fs = std::filesystem;

TEST_CASE("LevelLabel and LevelRank cover all levels", "[unit][ci][log]")
{
	using util::log::Level;
	REQUIRE(std::string(util::log::LevelLabel(Level::Trace)) == "trace");
	REQUIRE(std::string(util::log::LevelLabel(Level::Error)) == "error");
	REQUIRE(util::log::LevelRank(Level::Trace) < util::log::LevelRank(Level::Error));
}

TEST_CASE("FormatLogLine with ansi embeds color reset", "[unit][ci][log]")
{
	const std::string line = util::log::FormatLogLine(util::log::kPmvlTag, util::log::Level::Warn, "warned", true);
	REQUIRE(line.contains("\033["));
	REQUIRE(line.contains(util::log::kAnsiReset));
}

TEST_CASE("FormatLogLine colorizes PMON tag when ansiColors", "[unit][ci][log]")
{
	const std::string line = util::log::FormatLogLine(util::log::kPmonTag, util::log::Level::Info, "ready", true);
	REQUIRE(line.contains(util::log::kAnsiPmonTagColor));
	REQUIRE(line.contains("PMON"));
	REQUIRE(line.contains("info"));
}

TEST_CASE("FormatLogLine colorizes PB2 tag with its own color when ansiColors", "[unit][ci][log]")
{
	const std::string line = util::log::FormatLogLine(util::log::kPb2Tag, util::log::Level::Info, "ready", true);
	REQUIRE(line.contains(util::log::kAnsiPb2TagColor));
	REQUIRE(line.contains("PB2"));
	REQUIRE_FALSE(line.contains(util::log::kAnsiPmonTagColor));
}

TEST_CASE("FormatLogLine writes PB2 tag without escapes when ansi is off", "[unit][ci][log]")
{
	const std::string line = util::log::FormatLogLine(util::log::kPb2Tag, util::log::Level::Info, "ready", false);
	REQUIRE(line.contains("[PB2] [info] ready"));
	REQUIRE_FALSE(line.contains("\033["));
}

TEST_CASE("ShouldUseAnsiColorsForFd rejects invalid fd", "[unit][ci][log]")
{
	REQUIRE_FALSE(util::log::ShouldUseAnsiColorsForFd(-1));
}

TEST_CASE("ParseLogDestination accepts recorder log destinations", "[unit][ci][log]")
{
	REQUIRE(util::log::ParseLogDestination("stderr") == util::log::LogDestination::Stderr);
	REQUIRE(util::log::ParseLogDestination("/tmp/pmon-recorder.log") == util::log::LogDestination::File);
	REQUIRE(util::log::ParseLogDestination("off") == util::log::LogDestination::Disabled);
	REQUIRE(util::log::ParseLogDestination("NONE") == util::log::LogDestination::Disabled);
}

TEST_CASE("Recorder file logger truncates and omits ANSI", "[unit][ci][log]")
{
	const fs::path path = fs::temp_directory_path() / ("pmon-recorder-log-test-" + std::to_string(getpid()) + ".log");
	{
		std::ofstream seed(path);
		seed << "stale-content\n";
	}

	util::log::InitSpdlog(path.string(), "text");
	spdlog::set_level(spdlog::level::info);
	spdlog::info("file-test-message");

	std::ifstream file(path);
	const std::string contents{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
	util::log::InitSpdlog("stderr", "text");
	std::error_code ec;
	fs::remove(path, ec);

	REQUIRE_FALSE(contents.contains("stale-content"));
	REQUIRE(contents.contains("file-test-message"));
	REQUIRE_FALSE(contents.contains("\033["));
}

TEST_CASE("Recorder file logger with PB2 tag writes PB2 lines and no escapes", "[unit][ci][log]")
{
	const fs::path path = fs::temp_directory_path() / ("pmon-pb2-log-test-" + std::to_string(getpid()) + ".log");

	util::log::InitSpdlog(path.string(), "text", util::log::kPb2Tag);
	spdlog::set_level(spdlog::level::info);
	spdlog::info("pb2-file-test-message");
	spdlog::default_logger()->flush();

	std::ifstream file(path);
	const std::string contents{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
	util::log::InitSpdlog("stderr", "text");
	std::error_code ec;
	fs::remove(path, ec);

	REQUIRE(contents.contains("[PB2]"));
	REQUIRE(contents.contains("pb2-file-test-message"));
	REQUIRE_FALSE(contents.contains("[PMON]"));
	REQUIRE_FALSE(contents.contains("\033["));
}

TEST_CASE("Recorder file logger defaults to PMON tag", "[unit][ci][log]")
{
	const fs::path path = fs::temp_directory_path() / ("pmon-default-tag-test-" + std::to_string(getpid()) + ".log");

	util::log::InitSpdlog(path.string(), "text");
	spdlog::set_level(spdlog::level::info);
	spdlog::info("default-tag-test-message");
	spdlog::default_logger()->flush();

	std::ifstream file(path);
	const std::string contents{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
	util::log::InitSpdlog("stderr", "text");
	std::error_code ec;
	fs::remove(path, ec);

	REQUIRE(contents.contains("[PMON]"));
	REQUIRE_FALSE(contents.contains("[PB2]"));
}

TEST_CASE("Recorder JSONL logger with PB2 tag uses pb2 component", "[unit][ci][log]")
{
	const fs::path path = fs::temp_directory_path() / ("pmon-pb2-jsonl-test-" + std::to_string(getpid()) + ".log");

	util::log::InitSpdlog(path.string(), "jsonl", util::log::kPb2Tag);
	spdlog::set_level(spdlog::level::info);
	spdlog::info("pb2-jsonl-test-message");
	spdlog::default_logger()->flush();

	std::ifstream file(path);
	const std::string contents{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
	util::log::InitSpdlog("stderr", "text");
	std::error_code ec;
	fs::remove(path, ec);

	REQUIRE(contents.contains("\"component\":\"pb2\""));
	REQUIRE(contents.contains("pb2-jsonl-test-message"));
}

TEST_CASE("Recorder logger off remains disabled after applying a level", "[unit][ci][log]")
{
	util::log::InitSpdlog("off", "text");
	const auto sink = spdlog::default_logger()->sinks().front();
	const bool disabled = std::dynamic_pointer_cast<spdlog::sinks::null_sink_mt>(sink) != nullptr;
	util::log::ApplySpdlogLevel("trace");
	spdlog::info("disabled-test-message");
	spdlog::default_logger()->flush();

	REQUIRE(disabled);
	CHECK(spdlog::default_logger()->level() == spdlog::level::off);
	CHECK_FALSE(util::diag::RecorderLogEnabled(util::log::Level::Error));

	util::log::InitSpdlog("stderr", "text");
	util::log::ApplySpdlogLevel("info");
	CHECK(util::diag::RecorderLogEnabled(util::log::Level::Info));
}
