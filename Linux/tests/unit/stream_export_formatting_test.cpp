// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Measurement/StreamValueFormat.h>
#include <StreamFormatPresets.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <sstream>

namespace msr = pmon::lin::msr;
namespace pcom = pmon::lin::pcom;

TEST_CASE("EncodeByteCountForFormat converts bytes to gibibyte magnitudes", "[unit][ci][measurement]")
{
	const double gib = msr::EncodeByteCountForFormat(2.0 * 1024.0 * 1024.0 * 1024.0, pcom::fmt::kBytesExportGibi);
	REQUIRE_THAT(gib, Catch::Matchers::WithinAbs(2.0, 1e-9));
}

TEST_CASE("AppendExportCsvField renders integer epoch without decimals", "[unit][ci][measurement]")
{
	std::ostringstream oss;
	msr::AppendExportCsvField(oss, static_cast<std::uint64_t>(1'700'000'000ULL), pcom::fmt::kEpochSecondInteger);
	REQUIRE(oss.str() == "1700000000");
}

TEST_CASE("AppendExportCsvField applies export scale for byte metrics", "[unit][ci][measurement]")
{
	std::ostringstream oss;
	msr::AppendExportCsvField(oss, 1.0, pcom::fmt::kBytesExportGibi);
	REQUIRE(oss.str() == "1.000");
}

TEST_CASE("AppendExportCsvField hex does not leave stream in hex base for later integers", "[unit][ci][measurement]")
{
	std::ostringstream oss;
	msr::AppendExportCsvField(oss, static_cast<std::uint64_t>(0x1000ULL), pcom::fmt::kHexHandle);
	oss << ',';
	msr::AppendExportCsvField(oss, static_cast<std::int32_t>(60586), pcom::fmt::kOpaqueIdInteger);
	REQUIRE(oss.str() == "0x1000,60586");
}
