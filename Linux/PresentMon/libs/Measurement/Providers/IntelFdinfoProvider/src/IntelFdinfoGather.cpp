// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "IntelFdinfoGather.h"
#include "Parse.h"

#include <CommonUtilities/StringUtil.h>

#include <cstdint>
#include <dirent.h>

#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace pmon::lin::pcom {
namespace {
using pmon::lin::util::Trim;

struct FdinfoFileHeader
{
	std::string driver;
	std::string pciBdf;
	std::string clientId;
};

[[nodiscard]] std::optional<std::string> ParseKeyValueLine(const std::string& line, const std::string& key)
{
	if (!line.starts_with(key)) {
		return std::nullopt;
	}
	const auto colon = line.find(':');
	if (colon == std::string::npos) {
		return std::nullopt;
	}
	return Trim(line.substr(colon + 1));
}

[[nodiscard]] std::optional<uint64_t> ParseUint64Line(const std::string& line, const std::string& key)
{
	const auto value = ParseKeyValueLine(line, key);
	if (!value) {
		return std::nullopt;
	}
	return ParseUint64Field(*value);
}

[[nodiscard]] FdinfoFileHeader ParseFdinfoHeader(const std::string& path)
{
	FdinfoFileHeader header{};
	std::ifstream file(path);
	if (!file) {
		return header;
	}
	std::string line;
	while (std::getline(file, line)) {
		if (line.empty() || line[0] == ' ' || line[0] == '\t') {
			continue;
		}
		if (const auto driver = ParseKeyValueLine(line, "drm-driver")) {
			header.driver = *driver;
		} else if (const auto pdev = ParseKeyValueLine(line, "drm-pdev")) {
			header.pciBdf = *pdev;
		} else if (const auto clientId = ParseKeyValueLine(line, "drm-client-id")) {
			header.clientId = *clientId;
		}
		if (!header.driver.empty() && !header.pciBdf.empty() && !header.clientId.empty()) {
			break;
		}
	}
	return header;
}

void MergeFdinfoFile(const std::string& path, std::map<std::string, IntelFdinfoGpuState>& byBdf)
{
	std::ifstream file(path);
	if (!file) {
		return;
	}
	std::ostringstream content;
	content << file.rdbuf();
	MergeIntelFdinfoText(content.str(), byBdf);
}

[[nodiscard]] IntelFdinfoClientRcs ParseClientRcsFile(const std::string& path)
{
	IntelFdinfoClientRcs row{};
	std::ifstream file(path);
	if (!file) {
		return row;
	}
	std::string line;
	while (std::getline(file, line)) {
		if (line.empty() || line[0] == ' ' || line[0] == '\t') {
			continue;
		}
		if (const auto driver = ParseKeyValueLine(line, "drm-driver")) {
			if (*driver != "xe") {
				return IntelFdinfoClientRcs{};
			}
		} else if (const auto pdev = ParseKeyValueLine(line, "drm-pdev")) {
			row.pciBdf = *pdev;
		} else if (const auto clientId = ParseKeyValueLine(line, "drm-client-id")) {
			row.clientId = *clientId;
		} else if (const auto cycles = ParseUint64Line(line, "drm-cycles-rcs")) {
			row.cycles = *cycles;
		} else if (const auto total = ParseUint64Line(line, "drm-total-cycles-rcs")) {
			row.totalCycles = *total;
		}
	}
	if (row.clientId.empty() || row.pciBdf.empty()) {
		return IntelFdinfoClientRcs{};
	}
	return row;
}

void ApplyFdinfoVramLine(const std::string& line, uint64_t& vramBytes, const bool residentTierOnly)
{
	if (residentTierOnly) {
		if (const auto mem = ParseKeyValueLine(line, "drm-resident-local0")) {
			if (const auto bytes = ParseFdinfoMemoryBytes(*mem)) {
				vramBytes += *bytes;
			}
		} else if (const auto mem = ParseKeyValueLine(line, "drm-resident-system0")) {
			if (vramBytes == 0) {
				if (const auto bytes = ParseFdinfoMemoryBytes(*mem)) {
					vramBytes += *bytes;
				}
			}
		} else if (const auto mem = ParseKeyValueLine(line, "drm-resident-vram0")) {
			if (const auto bytes = ParseFdinfoMemoryBytes(*mem)) {
				vramBytes += *bytes;
			}
		} else if (const auto mem = ParseKeyValueLine(line, "drm-resident-gtt")) {
			if (vramBytes == 0) {
				if (const auto bytes = ParseFdinfoMemoryBytes(*mem)) {
					vramBytes += *bytes;
				}
			}
		}
		return;
	}
	if (vramBytes != 0) {
		return;
	}
	if (const auto mem = ParseKeyValueLine(line, "drm-total-local0")) {
		if (const auto bytes = ParseFdinfoMemoryBytes(*mem)) {
			vramBytes += *bytes;
		}
	} else if (const auto mem = ParseKeyValueLine(line, "drm-total-system0")) {
		if (vramBytes == 0) {
			if (const auto bytes = ParseFdinfoMemoryBytes(*mem)) {
				vramBytes += *bytes;
			}
		}
	}
}
} // namespace

void MergeIntelFdinfoText(const std::string& text, std::map<std::string, IntelFdinfoGpuState>& byBdf)
{
	std::string driver;
	std::string pciBdf;
	uint64_t engineNs = 0;
	uint64_t vramBytes = 0;

	std::istringstream stream(text);
	std::string line;
	while (std::getline(stream, line)) {
		if (line.empty() || line[0] == ' ' || line[0] == '\t') {
			continue;
		}
		if (const auto parsedDriver = ParseKeyValueLine(line, "drm-driver")) {
			driver = *parsedDriver;
		} else if (const auto pdev = ParseKeyValueLine(line, "drm-pdev")) {
			pciBdf = *pdev;
		} else if (const auto engine = ParseUint64Line(line, "drm-engine-render")) {
			engineNs += *engine;
		}
	}

	stream.clear();
	stream.seekg(0);
	while (std::getline(stream, line)) {
		if (line.empty() || line[0] == ' ' || line[0] == '\t') {
			continue;
		}
		ApplyFdinfoVramLine(line, vramBytes, true);
	}
	if (vramBytes == 0) {
		stream.clear();
		stream.seekg(0);
		while (std::getline(stream, line)) {
			if (line.empty() || line[0] == ' ' || line[0] == '\t') {
				continue;
			}
			ApplyFdinfoVramLine(line, vramBytes, false);
		}
	}

	if (pciBdf.empty()) {
		return;
	}
	if (driver != "i915" && driver != "xe") {
		return;
	}

	auto& merged = byBdf[pciBdf];
	merged.engineNs += engineNs;
	merged.vramBytes += vramBytes;
}

std::optional<std::string> ReadIntelFdinfoPciBdf(const std::string& path)
{
	const FdinfoFileHeader header = ParseFdinfoHeader(path);
	if (header.pciBdf.empty()) {
		return std::nullopt;
	}
	if (header.driver != "i915" && header.driver != "xe") {
		return std::nullopt;
	}
	return header.pciBdf;
}

std::vector<std::string> DiscoverIntelFdinfoPathsForDriver(const int workloadPid, const std::string& procRoot,
														   const std::string& driverName)
{
	std::vector<std::string> paths;
	if (workloadPid <= 0 || driverName.empty()) {
		return paths;
	}
	const std::string dirPath = procRoot + "/" + std::to_string(workloadPid) + "/fdinfo";
	DIR* dir = opendir(dirPath.c_str());
	if (dir == nullptr) {
		return paths;
	}

	std::set<std::string> clientIds;
	while (const dirent* entry = readdir(dir)) {
		if (entry->d_name[0] == '.') {
			continue;
		}
		const std::string path = dirPath + '/' + entry->d_name;
		const FdinfoFileHeader header = ParseFdinfoHeader(path);
		if (header.driver != driverName || header.clientId.empty() || header.pciBdf.empty()) {
			continue;
		}
		if (clientIds.contains(header.clientId)) {
			continue;
		}
		clientIds.insert(header.clientId);
		paths.push_back(path);
	}
	closedir(dir);
	return paths;
}

std::map<std::string, IntelFdinfoGpuState> GatherIntelFdinfoFromPaths(const std::vector<std::string>& paths)
{
	std::map<std::string, IntelFdinfoGpuState> byBdf;
	for (const auto& path : paths) {
		MergeFdinfoFile(path, byBdf);
	}
	return byBdf;
}

std::vector<IntelFdinfoClientRcs> GatherIntelFdinfoClientRcsFromPaths(const std::vector<std::string>& paths)
{
	std::vector<IntelFdinfoClientRcs> rows;
	for (const auto& path : paths) {
		IntelFdinfoClientRcs row = ParseClientRcsFile(path);
		if (row.clientId.empty()) {
			continue;
		}
		rows.push_back(std::move(row));
	}
	return rows;
}

double ComputeXeRcsUtilLoadPercent(const std::vector<IntelFdinfoClientRcs>& samples,
								   std::map<std::string, IntelFdinfoClientRcs>& previousByClient)
{
	double load = 0.0;
	for (const auto& sample : samples) {
		const std::string key = sample.clientId + '@' + sample.pciBdf;
		const auto prevIt = previousByClient.find(key);
		if (prevIt != previousByClient.end()) {
			const auto& prev = prevIt->second;
			if (sample.totalCycles >= prev.totalCycles && sample.cycles >= prev.cycles) {
				const uint64_t deltaTotal = sample.totalCycles - prev.totalCycles;
				const uint64_t deltaCycles = sample.cycles - prev.cycles;
				if (deltaTotal > 0) {
					load += (static_cast<double>(deltaCycles) / static_cast<double>(deltaTotal)) * 100.0;
				}
			}
		}
		previousByClient[key] = sample;
	}
	return load > 100.0 ? 100.0 : load;
}
} // namespace pmon::lin::pcom
