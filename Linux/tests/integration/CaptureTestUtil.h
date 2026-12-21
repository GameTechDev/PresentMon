// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace pmon::lin::test {
/// Waits up to `timeout` until the file at `logPath` contains `needle`; false on timeout. The file may not exist yet.
[[nodiscard]] inline bool WaitForLogLine(const std::filesystem::path& logPath, const std::string& needle,
										 const std::chrono::milliseconds timeout)
{
	const auto deadline = std::chrono::steady_clock::now() + timeout;
	while (true) {
		std::ifstream file(logPath);
		std::ostringstream text;
		text << file.rdbuf();
		if (text.str().find(needle) != std::string::npos) {
			return true;
		}
		if (std::chrono::steady_clock::now() >= deadline) {
			return false;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(20));
	}
}

/// Returns true when an X11 or Wayland display is available.
[[nodiscard]] inline bool HasGraphicalSession()
{
	const char* pDisplay = std::getenv("DISPLAY");
	const char* pWaylandDisplay = std::getenv("WAYLAND_DISPLAY");
	return (pDisplay != nullptr && pDisplay[0] != '\0') || (pWaylandDisplay != nullptr && pWaylandDisplay[0] != '\0');
}

/// Returns true when a native Wayland display is available.
[[nodiscard]] inline bool HasWaylandSession()
{
	const char* pWaylandDisplay = std::getenv("WAYLAND_DISPLAY");
	return pWaylandDisplay != nullptr && pWaylandDisplay[0] != '\0';
}

/// Returns true when an X11 or XWayland display is available.
[[nodiscard]] inline bool HasXcbSession()
{
	const char* pDisplay = std::getenv("DISPLAY");
	return pDisplay != nullptr && pDisplay[0] != '\0';
}

[[nodiscard]] inline std::string ShellQuote(const std::string& value)
{
	std::string quoted = "'";
	for (const char ch : value) {
		if (ch == '\'') {
			quoted += "'\\''";
		} else {
			quoted += ch;
		}
	}
	quoted += '\'';
	return quoted;
}

struct CaptureCommandResult
{
	int exitCode = -1;
	std::string combinedOutput;
};

[[nodiscard]] inline CaptureCommandResult RunCaptureCommand(const std::vector<std::string>& args)
{
	std::ostringstream command;
	for (std::size_t i = 0; i < args.size(); ++i) {
		if (i > 0) {
			command << ' ';
		}
		command << ShellQuote(args[i]);
	}

	CaptureCommandResult result{};
	FILE* pipe = popen((command.str() + " 2>&1").c_str(), "r");
	if (pipe == nullptr) {
		return result;
	}

	std::array<char, 512> buffer{};
	while (fgets(buffer.data(), (int)buffer.size(), pipe) != nullptr) {
		result.combinedOutput += buffer.data();
	}
	result.exitCode = pclose(pipe);
	if (result.exitCode != -1 && WIFEXITED(result.exitCode)) {
		result.exitCode = WEXITSTATUS(result.exitCode);
	}
	return result;
}

[[nodiscard]] inline std::optional<uint64_t> ParseUint64Field(const std::string& output, const std::string& key)
{
	const auto pos = output.find(key);
	if (pos == std::string::npos) {
		return std::nullopt;
	}
	const auto start = output.find_first_not_of(" \t", pos + key.size());
	if (start == std::string::npos) {
		return std::nullopt;
	}
	const auto end = output.find_first_of("\r\n", start);
	const auto field = output.substr(start, end == std::string::npos ? std::string::npos : end - start);
	try {
		return std::stoull(field);
	} catch (...) {
		return std::nullopt;
	}
}

[[nodiscard]] inline std::optional<double> ParseDoubleField(const std::string& output, const std::string& key)
{
	const auto pos = output.find(key);
	if (pos == std::string::npos) {
		return std::nullopt;
	}
	const auto start = output.find_first_not_of(" \t", pos + key.size());
	if (start == std::string::npos) {
		return std::nullopt;
	}
	const auto end = output.find_first_of("\r\n", start);
	const auto field = output.substr(start, end == std::string::npos ? std::string::npos : end - start);
	if (field.find("unavailable") != std::string::npos) {
		return std::nullopt;
	}
	try {
		return std::stod(field);
	} catch (...) {
		return std::nullopt;
	}
}

[[nodiscard]] inline std::vector<std::string> SplitCsvLine(const std::string& line)
{
	std::vector<std::string> fields;
	std::string field;
	for (const char ch : line) {
		if (ch == ',') {
			fields.push_back(field);
			field.clear();
		} else {
			field += ch;
		}
	}
	fields.push_back(field);
	return fields;
}

[[nodiscard]] inline std::optional<std::size_t> FindCsvColumnIndex(const std::vector<std::string>& headerFields,
																   const std::string& columnName)
{
	for (std::size_t i = 0; i < headerFields.size(); ++i) {
		if (headerFields[i] == columnName) {
			return i;
		}
	}
	return std::nullopt;
}

[[nodiscard]] inline bool EveryFrameCsvColumnHasSample(const std::filesystem::path& csvPath)
{
	std::ifstream file(csvPath);
	if (!file) {
		return false;
	}

	std::string line;
	if (!std::getline(file, line)) {
		return false;
	}
	const std::vector<std::string> headerFields = SplitCsvLine(line);
	if (headerFields.empty()) {
		return false;
	}
	std::vector<bool> sampled(headerFields.size(), false);
	std::size_t dataRows = 0;
	while (std::getline(file, line)) {
		if (line.empty() || line[0] == '#') {
			continue;
		}
		const std::vector<std::string> fields = SplitCsvLine(line);
		if (fields.size() != headerFields.size()) {
			return false;
		}
		++dataRows;
		for (std::size_t i = 0; i < fields.size(); ++i) {
			sampled[i] = sampled[i] || (!fields[i].empty() && fields[i] != "NA");
		}
	}
	return dataRows > 0 && std::ranges::all_of(sampled, [](const bool hasSample) { return hasSample; });
}

[[nodiscard]] inline bool HeaderHasCompatiblePresentColumns(const std::filesystem::path& csvPath)
{
	std::ifstream file(csvPath);
	if (!file) {
		return false;
	}
	std::string line;
	while (std::getline(file, line)) {
		if (line.empty() || line[0] == '#') {
			continue;
		}
		const auto headerFields = SplitCsvLine(line);
		if (FindCsvColumnIndex(headerFields, "SwapChainAddress") == std::nullopt) {
			continue;
		}
		return FindCsvColumnIndex(headerFields, "TimeInSeconds").has_value() &&
			   FindCsvColumnIndex(headerFields, "msBetweenPresents").has_value() &&
			   FindCsvColumnIndex(headerFields, "ProcessID").has_value() &&
			   FindCsvColumnIndex(headerFields, "TimeInMs") == std::nullopt &&
			   FindCsvColumnIndex(headerFields, "PresentedFrameTimeMs") == std::nullopt &&
			   FindCsvColumnIndex(headerFields, "ProcessId") == std::nullopt;
	}
	return false;
}

struct FrameCsvGpuStats
{
	std::size_t dataRows = 0;
	std::size_t applicationRows = 0;
	std::size_t gpuLoadRows = 0;
	std::size_t gpuMemoryTotalRows = 0;
	std::size_t gpuCoreClockRows = 0;
	double maxGpuLoad = 0.0;
	std::uint64_t maxGpuMemoryTotalBytes = 0;
	double maxGpuCoreClockMhz = 0.0;
	bool foundApplicationColumn = false;
	bool foundGpuUtilizationColumn = false;
	bool foundGpuMemoryTotalColumn = false;
	bool foundGpuFrequencyColumn = false;
};

[[nodiscard]] inline FrameCsvGpuStats AnalyzeFrameCsvGpuColumns(const std::filesystem::path& csvPath)
{
	FrameCsvGpuStats stats{};
	std::ifstream file(csvPath);
	if (!file) {
		return stats;
	}

	std::string line;
	std::optional<std::size_t> applicationIndex;
	std::optional<std::size_t> gpuUtilIndex;
	std::optional<std::size_t> gpuMemoryTotalIndex;
	std::optional<std::size_t> gpuFrequencyIndex;
	while (std::getline(file, line)) {
		if (line.empty() || line[0] == '#') {
			continue;
		}
		if (!gpuUtilIndex.has_value()) {
			const auto headerFields = SplitCsvLine(line);
			if (FindCsvColumnIndex(headerFields, "SwapChainAddress") == std::nullopt) {
				continue;
			}
			applicationIndex = FindCsvColumnIndex(headerFields, "Application");
			gpuUtilIndex = FindCsvColumnIndex(headerFields, "GPUUtilization");
			gpuMemoryTotalIndex = FindCsvColumnIndex(headerFields, "GPUMemTotalSize");
			gpuFrequencyIndex = FindCsvColumnIndex(headerFields, "GPUFrequency");
			stats.foundApplicationColumn = applicationIndex.has_value();
			stats.foundGpuUtilizationColumn = gpuUtilIndex.has_value();
			stats.foundGpuMemoryTotalColumn = gpuMemoryTotalIndex.has_value();
			stats.foundGpuFrequencyColumn = gpuFrequencyIndex.has_value();
			continue;
		}

		++stats.dataRows;
		const auto fields = SplitCsvLine(line);
		if (applicationIndex.has_value() && *applicationIndex < fields.size() && !fields[*applicationIndex].empty() &&
			fields[*applicationIndex] != "NA") {
			++stats.applicationRows;
		}
		if (gpuUtilIndex.has_value() && *gpuUtilIndex < fields.size() && !fields[*gpuUtilIndex].empty() &&
			fields[*gpuUtilIndex] != "NA") {
			++stats.gpuLoadRows;
			try {
				stats.maxGpuLoad = std::max(stats.maxGpuLoad, std::stod(fields[*gpuUtilIndex]));
			} catch (...) {
			}
		}
		if (gpuMemoryTotalIndex.has_value() && *gpuMemoryTotalIndex < fields.size() &&
			!fields[*gpuMemoryTotalIndex].empty() && fields[*gpuMemoryTotalIndex] != "NA") {
			++stats.gpuMemoryTotalRows;
			try {
				const std::uint64_t totalBytes = (std::uint64_t)std::stoull(fields[*gpuMemoryTotalIndex]);
				stats.maxGpuMemoryTotalBytes = std::max(stats.maxGpuMemoryTotalBytes, totalBytes);
			} catch (...) {
			}
		}
		if (gpuFrequencyIndex.has_value() && *gpuFrequencyIndex < fields.size() &&
			!fields[*gpuFrequencyIndex].empty() && fields[*gpuFrequencyIndex] != "NA") {
			++stats.gpuCoreClockRows;
			try {
				stats.maxGpuCoreClockMhz = std::max(stats.maxGpuCoreClockMhz, std::stod(fields[*gpuFrequencyIndex]));
			} catch (...) {
			}
		}
	}
	return stats;
}

[[nodiscard]] inline std::vector<double> ReadCsvDoubleColumn(const std::filesystem::path& csvPath,
															 const std::string& columnName)
{
	std::vector<double> values;
	std::ifstream file(csvPath);
	if (!file) {
		return values;
	}
	std::string line;
	std::optional<std::size_t> index;
	while (std::getline(file, line)) {
		if (line.empty() || line[0] == '#') {
			continue;
		}
		const auto fields = SplitCsvLine(line);
		if (!index.has_value()) {
			index = FindCsvColumnIndex(fields, columnName);
			continue;
		}
		if (*index < fields.size() && !fields[*index].empty() && fields[*index] != "NA") {
			try {
				values.push_back(std::stod(fields[*index]));
			} catch (...) {
			}
		}
	}
	return values;
}

[[nodiscard]] inline std::size_t CountCsvDataRows(const std::filesystem::path& csvPath)
{
	std::ifstream file(csvPath);
	if (!file) {
		return 0;
	}
	std::string line;
	std::size_t rows = 0;
	bool sawHeader = false;
	while (std::getline(file, line)) {
		if (line.empty() || line[0] == '#') {
			continue;
		}
		if (!sawHeader) {
			sawHeader = true;
			continue;
		}
		++rows;
	}
	return rows;
}
} // namespace pmon::lin::test
