// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "SteamAppResolve.h"

#include <CommonUtilities/ReadFileToString.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace fs = std::filesystem;
namespace util = pmon::lin::util;

namespace pmon::lin::msr::steam_app {
namespace {
[[nodiscard]] std::string ProcPath_(const int pid, std::string_view procRoot, std::string_view suffix)
{
	return std::string(procRoot) + "/" + std::to_string(pid) + std::string(suffix);
}

[[nodiscard]] std::optional<int> ReadParentPid_(const int pid, std::string_view procRoot)
{
	std::ifstream status(ProcPath_(pid, procRoot, "/status"));
	if (!status) {
		return std::nullopt;
	}
	std::string line;
	while (std::getline(status, line)) {
		if (!line.starts_with("PPid:")) {
			continue;
		}
		const auto tab = line.find('\t');
		if (tab == std::string::npos) {
			return std::nullopt;
		}
		return static_cast<int>(std::strtol(line.c_str() + tab + 1, nullptr, 10));
	}
	return std::nullopt;
}

[[nodiscard]] std::optional<std::uint32_t> ParseDecimalAppId_(std::string_view text)
{
	if (text.empty() || !std::isdigit(static_cast<unsigned char>(text.front()))) {
		return std::nullopt;
	}
	char* end = nullptr;
	const unsigned long value = std::strtoul(text.data(), &end, 10);
	if (end == text.data() || value == 0 || value > 0xFFFFFFFEUL) {
		return std::nullopt;
	}
	return static_cast<std::uint32_t>(value);
}

[[nodiscard]] std::optional<std::uint32_t> ParseAppIdFromEnvValue_(std::string_view value)
{
	return ParseDecimalAppId_(value);
}

[[nodiscard]] std::optional<std::uint32_t> ParseAppIdToken_(std::string_view token)
{
	constexpr std::string_view kSteamAppId = "SteamAppId=";
	constexpr std::string_view kSteamGameId = "SteamGameId=";
	constexpr std::string_view kAppId = "AppId=";
	if (token.starts_with(kSteamAppId)) {
		return ParseAppIdFromEnvValue_(token.substr(kSteamAppId.size()));
	}
	if (token.starts_with(kSteamGameId)) {
		return ParseAppIdFromEnvValue_(token.substr(kSteamGameId.size()));
	}
	if (token.starts_with(kAppId)) {
		return ParseAppIdFromEnvValue_(token.substr(kAppId.size()));
	}
	return std::nullopt;
}

[[nodiscard]] std::optional<std::uint32_t> ParseCompatDataPathAppId_(std::string_view path)
{
	const std::string_view marker = "/compatdata/";
	const auto pos = path.rfind(marker);
	if (pos == std::string_view::npos) {
		return std::nullopt;
	}
	const std::string_view tail = path.substr(pos + marker.size());
	const auto slash = tail.find('/');
	const std::string_view idPart = slash == std::string_view::npos ? tail : tail.substr(0, slash);
	return ParseDecimalAppId_(idPart);
}

[[nodiscard]] std::optional<std::uint32_t> ScanTokensForAppId_(std::string_view blob)
{
	for (std::size_t start = 0; start < blob.size();) {
		const std::size_t end = blob.find('\0', start);
		const std::string_view token =
			blob.substr(start, end == std::string_view::npos ? blob.size() - start : end - start);
		if (const auto appId = ParseAppIdToken_(token)) {
			return appId;
		}
		if (token.starts_with("STEAM_COMPAT_DATA_PATH=")) {
			if (const auto appId =
					ParseCompatDataPathAppId_(token.substr(std::string_view{"STEAM_COMPAT_DATA_PATH="}.size()))) {
				return appId;
			}
		}
		if (end == std::string_view::npos) {
			break;
		}
		start = end + 1;
	}
	return std::nullopt;
}

[[nodiscard]] std::optional<std::uint32_t> ReadAppIdFromEnviron_(const int pid, std::string_view procRoot)
{
	const std::string path = ProcPath_(pid, procRoot, "/environ");
	const std::string content = util::ReadFileToString(path);
	if (content.empty()) {
		return std::nullopt;
	}
	return ScanTokensForAppId_(content);
}

[[nodiscard]] std::optional<std::uint32_t> ReadAppIdFromCmdline_(const int pid, std::string_view procRoot)
{
	const std::string path = ProcPath_(pid, procRoot, "/cmdline");
	const std::string content = util::ReadFileToString(path);
	if (content.empty()) {
		return std::nullopt;
	}
	return ScanTokensForAppId_(content);
}

[[nodiscard]] std::optional<std::uint32_t> ResolveAppIdFromProcessTree_(const int workloadPid,
																		std::string_view procRoot)
{
	std::optional<std::uint32_t> found;
	int pid = workloadPid;
	for (int depth = 0; depth < 64 && pid > 1; ++depth) {
		if (const auto fromEnv = ReadAppIdFromEnviron_(pid, procRoot)) {
			found = *fromEnv;
		}
		if (const auto fromCmd = ReadAppIdFromCmdline_(pid, procRoot)) {
			found = *fromCmd;
		}
		if (found) {
			return found;
		}
		const auto parent = ReadParentPid_(pid, procRoot);
		if (!parent || *parent <= 0 || *parent == pid) {
			break;
		}
		pid = *parent;
	}
	return found;
}

[[nodiscard]] std::optional<std::string> ParseQuotedVdfField_(std::string_view content, std::string_view fieldName)
{
	const std::string needle = std::string{"\""} + std::string(fieldName) + "\"";
	const auto fieldPos = content.find(needle);
	if (fieldPos == std::string_view::npos) {
		return std::nullopt;
	}
	const auto quoteStart = content.find('"', fieldPos + needle.size());
	if (quoteStart == std::string_view::npos) {
		return std::nullopt;
	}
	const auto quoteEnd = content.find('"', quoteStart + 1);
	if (quoteEnd == std::string_view::npos || quoteEnd <= quoteStart + 1) {
		return std::nullopt;
	}
	return std::string(content.substr(quoteStart + 1, quoteEnd - quoteStart - 1));
}

[[nodiscard]] std::vector<fs::path> DefaultSteamAppManifestDirs_()
{
	std::vector<fs::path> dirs;
	if (const char* home = std::getenv("HOME")) {
		const fs::path homePath(home);
		dirs.push_back(homePath / ".local/share/Steam/steamapps");
		dirs.push_back(homePath / ".steam/root/steamapps");
		dirs.push_back(homePath / ".steam/steam/steamapps");
	}
	return dirs;
}

[[nodiscard]] std::vector<fs::path> ParseLibraryFolderSteamappsPaths_(std::string_view vdfContent)
{
	std::vector<fs::path> paths;
	for (std::size_t searchFrom = 0; searchFrom < vdfContent.size();) {
		const auto pathKey = vdfContent.find("\"path\"", searchFrom);
		if (pathKey == std::string_view::npos) {
			break;
		}
		const auto quoteStart = vdfContent.find('"', pathKey + 6);
		if (quoteStart == std::string_view::npos) {
			break;
		}
		const auto quoteEnd = vdfContent.find('"', quoteStart + 1);
		if (quoteEnd == std::string_view::npos || quoteEnd <= quoteStart + 1) {
			break;
		}
		fs::path libraryRoot(vdfContent.substr(quoteStart + 1, quoteEnd - quoteStart - 1));
		if (!libraryRoot.empty()) {
			paths.push_back(libraryRoot / "steamapps");
		}
		searchFrom = quoteEnd + 1;
	}
	return paths;
}

[[nodiscard]] std::vector<fs::path> DiscoverSteamAppManifestDirs_()
{
	std::vector<fs::path> dirs = DefaultSteamAppManifestDirs_();
	if (const char* home = std::getenv("HOME")) {
		const fs::path libraryFolders = fs::path(home) / ".steam/root/libraryfolders.vdf";
		const std::string vdf = util::ReadFileToString(libraryFolders.string());
		if (!vdf.empty()) {
			for (const fs::path& extra : ParseLibraryFolderSteamappsPaths_(vdf)) {
				dirs.push_back(extra);
			}
		}
		const fs::path libraryFoldersAlt = fs::path(home) / ".local/share/Steam/steamapps/libraryfolders.vdf";
		const std::string vdfAlt = util::ReadFileToString(libraryFoldersAlt.string());
		if (!vdfAlt.empty()) {
			for (const fs::path& extra : ParseLibraryFolderSteamappsPaths_(vdfAlt)) {
				dirs.push_back(extra);
			}
		}
	}
	std::sort(dirs.begin(), dirs.end());
	dirs.erase(std::unique(dirs.begin(), dirs.end()), dirs.end());
	return dirs;
}

[[nodiscard]] std::optional<std::string> LookupSteamAppName_(const std::uint32_t appId)
{
	const std::string manifestName = "appmanifest_" + std::to_string(appId) + ".acf";
	for (const fs::path& steamappsDir : DiscoverSteamAppManifestDirs_()) {
		const fs::path manifestPath = steamappsDir / manifestName;
		const std::string content = util::ReadFileToString(manifestPath.string());
		if (!content.empty()) {
			if (const auto name = ParseQuotedVdfField_(content, "name")) {
				if (!name->empty()) {
					return name;
				}
			}
		}
	}
	return std::nullopt;
}
} // namespace

std::optional<std::string> ReadProcessComm(const int pid, const std::string_view procRoot)
{
	const std::string path = ProcPath_(pid, procRoot, "/comm");
	const std::string content = util::ReadFileToString(path);
	if (content.empty()) {
		return std::nullopt;
	}
	std::string comm = content;
	while (!comm.empty() && (comm.back() == '\n' || comm.back() == '\r')) {
		comm.pop_back();
	}
	return comm.empty() ? std::optional<std::string>{} : std::optional<std::string>{comm};
}

SteamAppIdentity ResolveSteamAppIdentity(const int workloadPid, const std::string_view procRoot)
{
	SteamAppIdentity identity{};
	if (workloadPid <= 0) {
		return identity;
	}
	if (const auto appId = ResolveAppIdFromProcessTree_(workloadPid, procRoot)) {
		identity.appId = *appId;
		if (const auto name = LookupSteamAppName_(*appId)) {
			identity.appName = *name;
		}
	}
	return identity;
}
} // namespace pmon::lin::msr::steam_app
