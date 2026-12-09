// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <PresentBench2/JsonWriter.h>

#include <catch2/catch_test_macros.hpp>

TEST_CASE("presentbench2 json object serializes core types", "[ci][presentbench2]")
{
	pmon::lin::pb2::JsonObject obj;
	obj.SetString("name", "a\"b\\c");
	obj.SetBool("ok", true);
	obj.SetInt("n", -3);
	obj.SetUInt("u", 7);
	obj.SetDouble("d", 1.5);
	obj.SetRaw("nested", "{\"x\":1}");
	obj.SetArray("arr", {"1", "\"two\""});
	const std::string json = obj.Str();
	REQUIRE(json.find("\"name\":\"a\\\"b\\\\c\"") != std::string::npos);
	REQUIRE(json.find("\"ok\":true") != std::string::npos);
	REQUIRE(json.find("\"n\":-3") != std::string::npos);
	REQUIRE(json.find("\"u\":7") != std::string::npos);
	REQUIRE(json.find("\"nested\":{\"x\":1}") != std::string::npos);
	REQUIRE(json.find("\"arr\":[1,\"two\"]") != std::string::npos);
}
