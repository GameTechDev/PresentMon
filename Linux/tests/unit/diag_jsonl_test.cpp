// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <CommonUtilities/diag/RecorderLogEvent.h>
#include <CommonUtilities/diag/JsonlLogLine.h>
#include <CommonUtilities/diag/LogFields.h>
#include <CommonUtilities/diag/LogFormatMode.h>

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>
#include <spdlog/sinks/callback_sink.h>
#include <spdlog/spdlog.h>

#include <limits>
#include <memory>
#include <string>

namespace diag = pmon::lin::util::diag;
using Level = pmon::lin::util::log::Level;

TEST_CASE("ParseLogFormatMode accepts text and jsonl", "[unit][ci][diag]")
{
	REQUIRE(diag::ParseLogFormatMode("text") == diag::LogFormatMode::Text);
	REQUIRE(diag::ParseLogFormatMode("JSONL") == diag::LogFormatMode::Jsonl);
	REQUIRE_FALSE(diag::ParseLogFormatMode("xml").has_value());
}

TEST_CASE("LogFields renders the same data as JSON and text", "[unit][ci][diag]")
{
	diag::LogFields fields;
	fields.Add("spec", "@pmon/1 x").Add("fd", 3).Add("count", (uint64_t)7).Add("ok", true).Add("ratio", 0.5);
	REQUIRE(fields.JsonBody() == R"("spec":"@pmon/1 x","fd":3,"count":7,"ok":true,"ratio":0.5)");
	REQUIRE(fields.Text() == R"(spec="@pmon/1 x" fd=3 count=7 ok=true ratio=0.5)");

	diag::LogFields odd;
	odd.Add("nan", std::numeric_limits<double>::quiet_NaN()).Add("quote", "a\"b\n");
	const nlohmann::json parsed = nlohmann::json::parse("{" + odd.JsonBody() + "}");
	REQUIRE(parsed["nan"].is_null());
	REQUIRE(parsed["quote"] == "a\"b\n");
}

TEST_CASE("FormatJsonlLogLine emits one parseable object with nested fields", "[unit][ci][diag]")
{
	const diag::LogFields fields = diag::LogFields{}.Add("fd", 3).Add("peer_pid", 42);
	const std::string line = diag::FormatJsonlLogLine({
		.level = Level::Warn,
		.component = "recorder",
		.eventCode = "ipc.accept",
		.message = "accepted \"client\"",
		.fields = &fields,
		.pid = 1,
		.tid = 2,
	});
	REQUIRE(line.ends_with("}\n"));
	REQUIRE(line.find('\n') == line.size() - 1);
	const nlohmann::json parsed = nlohmann::json::parse(line);
	REQUIRE(parsed["component"] == "recorder");
	REQUIRE(parsed["event"] == "ipc.accept");
	REQUIRE(parsed["message"] == "accepted \"client\"");
	REQUIRE(parsed["fields"]["fd"] == 3);
	REQUIRE(parsed["fields"]["peer_pid"] == 42);
	REQUIRE(parsed["pid"] == 1);
	REQUIRE(parsed["tid"] == 2);
	REQUIRE(parsed["mono_ns"].is_number_integer());
	const std::string ts = parsed["ts"];
	REQUIRE(ts.size() == 24);
	REQUIRE(ts[10] == 'T');
	REQUIRE(ts.ends_with('Z'));
}

TEST_CASE("FormatJsonlLogLine omits fields when none are attached", "[unit][ci][diag]")
{
	const std::string line =
		diag::FormatJsonlLogLine({.level = Level::Info, .component = "framework", .message = "plain", .pid = 1});
	const nlohmann::json parsed = nlohmann::json::parse(line);
	REQUIRE_FALSE(parsed.contains("fields"));
	REQUIRE(parsed["event"] == "");
}

TEST_CASE("FormatTextEventSuffix brackets code and fields", "[unit][ci][diag]")
{
	const diag::LogFields fields = diag::LogFields{}.Add("pid", 9);
	REQUIRE(diag::FormatTextEventSuffix("presenter.locked", &fields) == " [presenter.locked pid=9]");
	REQUIRE(diag::FormatTextEventSuffix("ipc.accept", nullptr) == " [ipc.accept]");
	REQUIRE(diag::FormatTextEventSuffix("", nullptr).empty());
}

TEST_CASE("Recorder LogEvent exposes its code and fields only while the record is logged", "[unit][ci][diag]")
{
	std::string seenCode;
	std::string seenFields;
	std::string seenMessage;
	auto sink = std::make_shared<spdlog::sinks::callback_sink_mt>([&](const spdlog::details::log_msg& msg) {
		seenMessage.assign(msg.payload.data(), msg.payload.size());
		if (const diag::ActiveLogEvent* event = diag::CurrentRecorderLogEvent()) {
			seenCode = std::string(event->code);
			seenFields = event->fields->Text();
		}
	});
	auto previous = spdlog::default_logger();
	spdlog::set_default_logger(std::make_shared<spdlog::logger>("diag-test", sink));
	spdlog::set_level(spdlog::level::info);

	diag::LogEvent(Level::Info, "ipc.layer.dropped", diag::LogFields{}.Add("count", 5), "dropped {}", 5);
	REQUIRE(seenCode == "ipc.layer.dropped");
	REQUIRE(seenFields == "count=5");
	REQUIRE(seenMessage == "dropped 5");
	REQUIRE(diag::CurrentRecorderLogEvent() == nullptr);

	seenCode.clear();
	diag::LogEvent(Level::Debug, "filtered", diag::LogFields{}, "not emitted");
	REQUIRE(seenCode.empty());

	spdlog::set_default_logger(previous);
}
