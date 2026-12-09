// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <PresentBench2/ControlServer.h>

#include <catch2/catch_test_macros.hpp>
#include <stdexcept>
#include <string>

TEST_CASE("presentbench2 control framing and dispatch", "[ci][presentbench2]")
{
	pmon::lin::pb2::ControlServer server;
	server.SetHandlers({
		{"ping", [](const std::string&) { return "ping-ok"; }},
		{"echo", [](const std::string& arg) { return arg.empty() ? "empty" : arg; }},
	});
	REQUIRE(server.HandleCommand("%ping") == "ping-ok");
	REQUIRE(server.HandleCommand("ping\r\n") == "ping-ok");
	REQUIRE(server.HandleCommand("%echo {\"a\":1}") == "{\"a\":1}");
	REQUIRE(server.HandleCommand("%unknown") == "error: unknown command unknown");
	REQUIRE(pmon::lin::pb2::ControlServer::FormatResponse("ping-ok") == "%%{ping-ok}%%\n");
}

TEST_CASE("presentbench2 control handler exceptions become errors", "[ci][presentbench2]")
{
	pmon::lin::pb2::ControlServer server;
	server.SetHandlers({
		{"boom", [](const std::string&) -> std::string { throw std::runtime_error("bad json"); }},
	});
	REQUIRE(server.HandleCommand("%boom") == "error: bad json");
}

TEST_CASE("presentbench2 wait request parses values and caps blocking", "[unit][ci][presentbench2]")
{
	namespace pb2 = pmon::lin::pb2;
	const auto parsed = pb2::ParseWaitForFrameRequest(R"({"appFrameId":42,"timeoutMs":90000})");
	REQUIRE(parsed.appFrameId == 42u);
	REQUIRE(parsed.timeoutMs == 5000u);

	const auto defaults = pb2::ParseWaitForFrameRequest("{}");
	REQUIRE(defaults.appFrameId == 1u);
	REQUIRE(defaults.timeoutMs == 5000u);
}

TEST_CASE("presentbench2 wait request rejects invalid app frame ids", "[unit][ci][presentbench2]")
{
	namespace pb2 = pmon::lin::pb2;
	REQUIRE_THROWS_AS(pb2::ParseWaitForFrameRequest(R"({"appFrameId":"12"})"), std::invalid_argument);
	REQUIRE_THROWS_AS(pb2::ParseWaitForFrameRequest(R"({"appFrameId":12oops})"), std::invalid_argument);
	REQUIRE_THROWS_AS(pb2::ParseWaitForFrameRequest(R"({"appFrameId":4294967296})"), std::invalid_argument);
	REQUIRE_THROWS_AS(pb2::ParseWaitForFrameRequest(R"({"appFrameId":0})"), std::invalid_argument);
	REQUIRE_THROWS_AS(pb2::ParseWaitForFrameRequest(R"({"appFrameId":-1})"), std::invalid_argument);
}

TEST_CASE("presentbench2 wait request rejects invalid timeout values", "[unit][ci][presentbench2]")
{
	namespace pb2 = pmon::lin::pb2;
	REQUIRE_THROWS_AS(pb2::ParseWaitForFrameRequest(R"({"timeoutMs":"10"})"), std::invalid_argument);
	REQUIRE_THROWS_AS(pb2::ParseWaitForFrameRequest(R"({"timeoutMs":4294967296})"), std::invalid_argument);
}

TEST_CASE("presentbench2 invalid wait request returns an error without waiting", "[unit][ci][presentbench2]")
{
	namespace pb2 = pmon::lin::pb2;
	bool waitCalled = false;
	pb2::ControlServer server;
	server.SetHandlers({
		{"wait-for-frame",
		 [&](const std::string& arg) {
			 const auto request = pb2::ParseWaitForFrameRequest(arg);
			 waitCalled = true;
			 return std::to_string(request.appFrameId);
		 }},
	});

	REQUIRE(server.HandleCommand(R"(%wait-for-frame {"appFrameId":0})") ==
			"error: invalid appFrameId: value must be nonzero");
	REQUIRE_FALSE(waitCalled);
}
