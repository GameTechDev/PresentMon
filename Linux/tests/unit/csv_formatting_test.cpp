// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "Aggregation/FrameRecord.h"
#include "catch2/matchers/catch_matchers.hpp"
#include <Reporting/CsvFormatting.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <optional>
#include <sstream>
#include <string>

namespace rpt = pmon::lin::rpt;
namespace agg = pmon::lin::agg;

TEST_CASE("BytesToGib converts byte counts", "[unit][ci][reporting]")
{
	REQUIRE_FALSE(rpt::BytesToGib(std::nullopt).has_value());
	const auto gib = rpt::BytesToGib(2.0 * rpt::kBytesPerGib);
	REQUIRE(gib.has_value());
	REQUIRE_THAT(*gib, Catch::Matchers::WithinAbs(2.0, 1e-9));
}

TEST_CASE("AppendOptionalDouble writes empty field when unset", "[unit][ci][reporting]")
{
	std::ostringstream oss;
	rpt::AppendOptionalDouble(oss, std::nullopt);
	REQUIRE(oss.str().empty());
	oss.str({});
	oss.clear();
	rpt::AppendOptionalDouble(oss, 1.23456, 2);
	REQUIRE(oss.str() == "1.23");
}

namespace msr = pmon::lin::msr;

TEST_CASE("LookupFrameMetric reads associated metrics map", "[unit][ci][reporting]")
{
	agg::FrameRecord frame{};
	frame.associatedMetrics.emplace(msr::StreamId{10}, 50.0);
	REQUIRE(rpt::LookupFrameMetric(frame, msr::StreamId{10}) == 50.0);
	REQUIRE_FALSE(rpt::LookupFrameMetric(frame, msr::StreamId{99}).has_value());
}

TEST_CASE("FormatSwapChainAddress emits uppercase hex with 0x prefix", "[unit][ci][reporting]")
{
	REQUIRE(rpt::FormatSwapChainAddress(0x1000) == "0x1000");
	REQUIRE(rpt::FormatSwapChainAddress(42) == "0x2A");
}

TEST_CASE("PathForLogMessage resolves relative paths", "[unit][ci][reporting]")
{
	const std::string resolved = rpt::PathForLogMessage(".");
	REQUIRE(!resolved.empty());
}
