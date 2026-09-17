// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Measurement/StreamCatalogDescribe.h>
#include <StreamFormatPresets.h>
#include <StreamPollPresets.h>

#include <catch2/catch_test_macros.hpp>
#include <sstream>

namespace msr = pmon::lin::msr;
namespace pcom = pmon::lin::pcom;

TEST_CASE("DescribeValueKind returns stable labels", "[unit][ci][measurement]")
{
	REQUIRE(msr::DescribeValueKind(msr::ValueKind::Float) == "float");
	REQUIRE(msr::DescribeValueKind(msr::ValueKind::Hex) == "hex");
}

TEST_CASE("AppendStreamCatalogFormatColumns encodes format and poll presets", "[unit][ci][measurement]")
{
	std::ostringstream oss;
	msr::AppendStreamCatalogFormatColumns(oss, pcom::fmt::kMillisecondsFloat, pcom::poll::kEventDriven);
	const std::string line = oss.str();
	REQUIRE(line.find("float\t") != std::string::npos);
	REQUIRE(line.find("\tsecond\t") != std::string::npos);
	REQUIRE(line.find("\tmilli\t") != std::string::npos);
	REQUIRE(line.find("\tevent_driven\t") != std::string::npos);
	REQUIRE(line.find("\t-\t-\t-") != std::string::npos);
}

TEST_CASE("AppendStreamCatalogFormatColumns shows polled catalog period fields", "[unit][ci][measurement]")
{
	std::ostringstream oss;
	msr::AppendStreamCatalogFormatColumns(oss, pcom::fmt::kDefaultFloat, pcom::poll::kPolledTelemetry);
	const std::string line = oss.str();
	REQUIRE(line.find("\tpolled\t") != std::string::npos);
	REQUIRE(line.find("100.0") != std::string::npos);
}

TEST_CASE("AppendStreamCatalogFormatColumns encodes session_relative_time", "[unit][ci][measurement]")
{
	msr::StreamValueFormat format = pcom::fmt::kMillisecondsFloat;
	format.sessionRelativeTime = true;
	std::ostringstream oss;
	msr::AppendStreamCatalogFormatColumns(oss, format, pcom::poll::kEventDriven);
	REQUIRE(oss.str().find("\tyes\t") != std::string::npos);
}

TEST_CASE("ListCatalogAvailability defers workload rows until workload catalog lock", "[unit][ci][measurement]")
{
	REQUIRE(msr::ListCatalogAvailability(msr::StreamBindingRequirement::WorkloadPid, true, false, false) ==
			msr::StreamCatalogAvailability::Pending);
	REQUIRE(msr::ListCatalogAvailability(msr::StreamBindingRequirement::WorkloadPid, true, true, false) ==
			msr::StreamCatalogAvailability::Available);
	REQUIRE(msr::ListCatalogAvailability(msr::StreamBindingRequirement::WorkloadPid, true, true, true) ==
			msr::StreamCatalogAvailability::Available);
	REQUIRE(msr::ListCatalogAvailability(msr::StreamBindingRequirement::None, false, false, false) ==
			msr::StreamCatalogAvailability::Unavailable);
}

TEST_CASE("PrintStreamCatalogCsv emits comma-separated header and rows", "[unit][ci][measurement]")
{
	msr::StreamCatalog catalog;
	catalog.global.push_back({.catalogId = "#id,quote",
							  .csvColumnName = "col",
							  .exportOrdinal = 1,
							  .streamId = msr::StreamId{1},
							  .valueFormat = pcom::fmt::kCountInteger,
							  .pollSchedule = pcom::poll::kEventDriven,
							  .availability = msr::StreamCatalogAvailability::Available});
	std::ostringstream oss;
	msr::PrintStreamCatalogCsv(oss, catalog);
	const std::string text = oss.str();
	REQUIRE(text.starts_with("catalog_id,csv_column,export_ordinal"));
	REQUIRE(text.find("resolution_scope") != std::string::npos);
	REQUIRE(text.find(",status,") != std::string::npos);
	REQUIRE(text.find(",visibility,") == std::string::npos);
	REQUIRE(text.find("\"#id,quote\"") != std::string::npos);
	REQUIRE(text.find("\n") != std::string::npos);
}

TEST_CASE("PrintStreamCatalogCsv with show-private includes visibility column", "[unit][ci][measurement]")
{
	msr::StreamCatalog catalog;
	catalog.global.push_back({.catalogId = "#present_start_ms",
							  .csvColumnName = "PresentStartMs",
							  .visibility = msr::StreamVisibility::Private,
							  .streamId = msr::StreamId{1},
							  .valueFormat = pcom::fmt::kMillisecondsFloat,
							  .pollSchedule = pcom::poll::kEventDriven,
							  .availability = msr::StreamCatalogAvailability::Available});
	std::ostringstream oss;
	msr::PrintStreamCatalogCsv(oss, catalog, msr::StreamCatalogListOptions{.showPrivate = true});
	const std::string text = oss.str();
	REQUIRE(text.find(",visibility,") != std::string::npos);
	REQUIRE(text.find("#present_start_ms") != std::string::npos);
	REQUIRE(text.find(",private,") != std::string::npos);
}

TEST_CASE("PrintStreamCatalog aligns columns", "[unit][ci][measurement]")
{
	msr::StreamCatalog catalog;
	catalog.global.push_back({.catalogId = "#short",
							  .csvColumnName = "A",
							  .exportOrdinal = 1,
							  .streamId = msr::StreamId{1},
							  .valueFormat = pcom::fmt::kCountInteger,
							  .pollSchedule = pcom::poll::kPolledTelemetry});
	catalog.global.push_back({.catalogId = "#much_longer_catalog_id",
							  .csvColumnName = "B",
							  .exportOrdinal = 2,
							  .streamId = msr::StreamId{2},
							  .valueFormat = pcom::fmt::kDefaultFloat,
							  .pollSchedule = pcom::poll::kEventDriven});
	std::ostringstream oss;
	msr::PrintStreamCatalog(oss, catalog);
	const std::string text = oss.str();
	REQUIRE(text.find("catalog_id") != std::string::npos);
	const auto headerEnd = text.find('\n');
	REQUIRE(headerEnd != std::string::npos);
	const std::string header = text.substr(0, headerEnd);
	const std::string row1 = text.substr(headerEnd + 1, text.find('\n', headerEnd + 1) - headerEnd - 1);
	REQUIRE(header.size() == row1.size());
}
