// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "IntelRaplGather.h"
#include "Parse.h"
#include "ReusableTextFile.h"

#include <CommonUtilities/ReadFileToString.h>

#include <cstdint>
#include <optional>
#include <ranges>
#include <string>

namespace pmon::lin::pcom {
namespace {
namespace vi = std::views;

using pmon::lin::util::ReadFileToString;

/// Reads the `name` file from an intel-rapl domain directory (first line, no newline).
[[nodiscard]] std::optional<std::string> ReadDomainName(const std::string& domainDir)
{
	const auto content = ReadFileToString(domainDir + "/name");
	if (content.empty()) {
		return std::nullopt;
	}
	std::string name;
	for (const char ch : content) {
		if (ch == '\n' || ch == '\r') {
			break;
		}
		name.push_back(ch);
	}
	if (name.empty()) {
		return std::nullopt;
	}
	return name;
}
} // namespace

std::optional<std::string> DiscoverIntelRaplPackageEnergyPath(const std::string& intelRaplRoot,
															  RaplPathReadable isReadable)
{
	for (const int index : vi::iota(0, 32)) {
		const std::string domainDir = intelRaplRoot + "/intel-rapl:" + std::to_string(index);
		const auto name = ReadDomainName(domainDir);
		if (!name || !name->starts_with("package")) {
			continue;
		}
		const std::string energyPath = domainDir + "/energy_uj";
		if (!isReadable(energyPath)) {
			continue;
		}
		return energyPath;
	}
	return std::nullopt;
}

std::optional<uint64_t> ReadRaplEnergyUj(ReusableTextFile& energyFile)
{
	const auto line = energyFile.ReadFirstLine();
	if (!line) {
		return std::nullopt;
	}
	return ParseUint64Field(*line);
}

std::optional<uint64_t> ReadRaplEnergyUj(const std::string& energyPath)
{
	ReusableTextFile file;
	if (!file.Open(energyPath)) {
		return std::nullopt;
	}
	return ReadRaplEnergyUj(file);
}

std::optional<uint64_t> ReadRaplMaxEnergyRangeUj(const std::string& energyPath)
{
	const std::string& path = energyPath;
	const auto slash = path.rfind('/');
	if (slash == std::string::npos) {
		return std::nullopt;
	}
	const auto content = ReadFileToString(path.substr(0, slash) + "/max_energy_range_uj");
	if (content.empty()) {
		return std::nullopt;
	}
	return ParseUint64Field(content);
}
} // namespace pmon::lin::pcom
