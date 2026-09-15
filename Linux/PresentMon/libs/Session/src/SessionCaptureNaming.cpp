// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "SessionCaptureNaming.h"

#include <chrono>
#include <ctime>
#include <filesystem>
#include <iomanip>
#include <sstream>
#include <string>
#include <string_view>

namespace fs = std::filesystem;

namespace pmon::lin::ses {
namespace {
[[nodiscard]] std::string FormatLocalTimeYmdHms_(const std::time_t seconds)
{
	std::tm localTime{};
#if defined(_WIN32)
	localtime_s(&localTime, &seconds);
#else
	localtime_r(&seconds, &localTime);
#endif
	std::ostringstream oss;
	oss << std::setfill('0') << std::setw(4) << (localTime.tm_year + 1900) << std::setw(2) << (localTime.tm_mon + 1)
		<< std::setw(2) << localTime.tm_mday << std::setw(2) << localTime.tm_hour << std::setw(2) << localTime.tm_min
		<< std::setw(2) << localTime.tm_sec;
	return oss.str();
}
} // namespace

std::string FormatCaptureTimestampYmdHms(const std::chrono::system_clock::time_point timePoint)
{
	const std::time_t seconds = std::chrono::system_clock::to_time_t(timePoint);
	return FormatLocalTimeYmdHms_(seconds);
}

std::string SanitizeCaptureFileStem(std::string stem)
{
	if (stem.empty()) {
		return stem;
	}
	for (char& ch : stem) {
		if (ch == '/' || ch == '\\' || ch == ':' || ch == '*' || ch == '?' || ch == '"' || ch == '<' || ch == '>' ||
			ch == '|') {
			ch = '_';
		}
	}
	while (!stem.empty() && (stem.back() == ' ' || stem.back() == '.')) {
		stem.pop_back();
	}
	return stem;
}

std::string ResolveSteamCaptureFileStem(const SteamCaptureNamingInput& input, const std::string_view timestampYmdHms)
{
	const std::string prefix = input.steamAppName.empty() ? "steam" : SanitizeCaptureFileStem(input.steamAppName);
	return prefix + "_" + std::string(timestampYmdHms);
}

fs::path ResolveSteamCaptureOutputBase(const fs::path& outNameArg, const SteamCaptureNamingInput& input,
									   const std::string_view timestampYmdHms)
{
	const std::string stem = ResolveSteamCaptureFileStem(input, timestampYmdHms);
	const fs::path dir = outNameArg.parent_path();
	if (dir.empty()) {
		return fs::path(stem);
	}
	return dir / stem;
}
} // namespace pmon::lin::ses
