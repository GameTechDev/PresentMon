// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "IntelRaplPermission.h"
#include "IntelRaplGather.h"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

namespace pcom = pmon::lin::pcom;

namespace {
void WriteFile(const std::filesystem::path& path, const std::string& body)
{
	std::filesystem::create_directories(path.parent_path());
	std::ofstream file(path);
	file << body;
}

[[nodiscard]] std::filesystem::path TempRaplRoot()
{
	const auto root = std::filesystem::temp_directory_path() / "pmon_rapl_permission_test";
	std::error_code ec;
	std::filesystem::remove_all(root, ec);
	std::filesystem::create_directories(root);
	return root;
}
} // namespace

TEST_CASE("rapl permission hint is empty when process can read package energy", "[unit][telemetry][rapl]")
{
	if (!pcom::DiscoverIntelRaplPackageEnergyPath()) {
		SKIP("Intel RAPL package energy_uj not readable in this environment");
	}
	REQUIRE_FALSE(pcom::IntelRaplPermissionHintForProcess().has_value());
}

TEST_CASE("rapl permission hint is empty when no package energy sysfs exists", "[unit][ci][telemetry][rapl]")
{
	const auto root = TempRaplRoot();
	REQUIRE_FALSE(pcom::IntelRaplPermissionHint(
					  root.string(), [](const std::string&) { return true; }, [](const std::string&) { return true; })
					  .has_value());
}

TEST_CASE("rapl permission hint is empty when energy path is readable", "[unit][ci][telemetry][rapl]")
{
	const auto root = TempRaplRoot();
	WriteFile(root / "intel-rapl:0/name", "package-0\n");
	WriteFile(root / "intel-rapl:0/energy_uj", "1\n");
	REQUIRE_FALSE(pcom::IntelRaplPermissionHint(
					  root.string(), [](const std::string&) { return true; }, [](const std::string&) { return false; })
					  .has_value());
}

TEST_CASE("rapl permission hint mentions powercap when energy exists but is unreadable and not in group",
		  "[unit][ci][telemetry][rapl]")
{
	const auto root = TempRaplRoot();
	WriteFile(root / "intel-rapl:0/name", "package-0\n");
	WriteFile(root / "intel-rapl:0/energy_uj", "1\n");
	const std::optional<std::string> hint = pcom::IntelRaplPermissionHint(
		root.string(), [](const std::string&) { return false; }, [](const std::string&) { return false; });
	REQUIRE(hint.has_value());
	REQUIRE(hint->find("powercap") != std::string::npos);
	REQUIRE(hint->find("newgrp powercap") != std::string::npos);
}

TEST_CASE("rapl permission hint is shorter when process is in powercap group but energy unreadable",
		  "[unit][ci][telemetry][rapl]")
{
	const auto root = TempRaplRoot();
	WriteFile(root / "intel-rapl:0/name", "package-0\n");
	WriteFile(root / "intel-rapl:0/energy_uj", "1\n");
	const std::optional<std::string> hint = pcom::IntelRaplPermissionHint(
		root.string(), [](const std::string&) { return false; }, [](const std::string&) { return true; });
	REQUIRE(hint.has_value());
	REQUIRE(hint->find("install-powercap-rapl-permissions") != std::string::npos);
	REQUIRE(hint->find("newgrp powercap") == std::string::npos);
}
