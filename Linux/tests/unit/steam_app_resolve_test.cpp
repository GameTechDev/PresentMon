// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "SteamAppResolve.h"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <string>

namespace fs = std::filesystem;
namespace steam = pmon::lin::msr::steam_app;

namespace {
void WriteText_(const fs::path& path, const std::string& content)
{
	fs::create_directories(path.parent_path());
	std::ofstream out(path);
	REQUIRE(out);
	out << content;
}

void WriteProcTreeForAppId_(const fs::path& procRoot, const int workloadPid, const int parentPid,
							const std::string& environBlob)
{
	WriteText_(procRoot / std::to_string(workloadPid) / "comm", "cs2\n");
	WriteText_(procRoot / std::to_string(workloadPid) / "status", "PPid:\t" + std::to_string(parentPid) + "\n");
	WriteText_(procRoot / std::to_string(workloadPid) / "environ", environBlob);
	WriteText_(procRoot / std::to_string(workloadPid) / "cmdline", std::string{});
	WriteText_(procRoot / std::to_string(parentPid) / "status", "PPid:\t1\n");
	WriteText_(procRoot / std::to_string(parentPid) / "environ", std::string{});
	WriteText_(procRoot / std::to_string(parentPid) / "cmdline", std::string{});
}
} // namespace

TEST_CASE("ResolveSteamAppIdentity reads SteamAppId from process environ", "[unit][ci][steam]")
{
	const fs::path procRoot = fs::temp_directory_path() / "pmon-steam-appid-test";
	fs::remove_all(procRoot);
	using std::string_literals::operator""s;
	const std::string environBlob = "SteamAppId=730\0SteamGameId=730\0"s;
	WriteProcTreeForAppId_(procRoot, 4242, 4000, environBlob);

	const steam::SteamAppIdentity identity = steam::ResolveSteamAppIdentity(4242, procRoot.string());
	REQUIRE(identity.appId == 730U);
	fs::remove_all(procRoot);
}

TEST_CASE("ReadProcessComm returns linux comm", "[unit][ci][steam]")
{
	const fs::path procRoot = fs::temp_directory_path() / "pmon-steam-comm-test";
	fs::remove_all(procRoot);
	WriteText_(procRoot / "5150" / "comm", "vkcube\n");
	REQUIRE(steam::ReadProcessComm(5150, procRoot.string()) == "vkcube");
	fs::remove_all(procRoot);
}
