// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "CommonUtilities/log/LogLevel.h"
#include <CommonUtilities/log/LogFormat.h>

#include <chrono>
#include <format>
#include <string>
#include <utility>

namespace pmon::lin::util::log {
namespace chro = std::chrono;

const char* LevelLabel(const Level level)
{
	switch (level) {
	case Level::Trace:
		return "trace";
	case Level::Debug:
		return "debug";
	case Level::Info:
		return "info";
	case Level::Warn:
		return "warn";
	case Level::Error:
		return "error";
	}
	std::unreachable();
}

int LevelRank(const Level level)
{
	switch (level) {
	case Level::Trace:
		return 0;
	case Level::Debug:
		return 1;
	case Level::Info:
		return 2;
	case Level::Warn:
		return 3;
	case Level::Error:
		return 4;
	}
	std::unreachable();
}

std::string FormatLogTimestamp()
{
	const chro::system_clock::time_point now = chro::system_clock::now();
	const auto seconds = chro::floor<chro::seconds>(now);
	const auto ms = chro::duration_cast<chro::milliseconds>(now - seconds).count();
	return std::format("{:%Y-%m-%d %H:%M:%S}.{:03}", seconds, ms);
}

namespace {
/// Highlight escape for a known tag, or null for a tag without its own color.
const char* TagColorFor_(const std::string& tag)
{
	if (tag == kPmvlTag) {
		return kAnsiPmvlTagColor;
	}
	if (tag == kPmonTag) {
		return kAnsiPmonTagColor;
	}
	if (tag == kPb2Tag) {
		return kAnsiPb2TagColor;
	}
	return nullptr;
}
} // namespace

std::string FormatLogLine(const std::string& tag, const Level level, const std::string& message, const bool ansiColors)
{
	const std::string timestamp = FormatLogTimestamp();
	const char* label = LevelLabel(level);
	if (ansiColors) {
		if (const char* tagColor = TagColorFor_(tag); tagColor != nullptr) {
			return std::format("[{}] [{}{}{}] [{}{}{}] {}\n", timestamp, tagColor, tag, kAnsiReset,
							   AnsiColorForLevel(level), label, kAnsiReset, message);
		}
		return std::format("[{}] [{}] [{}{}{}] {}\n", timestamp, tag, AnsiColorForLevel(level), label, kAnsiReset,
						   message);
	}
	return std::format("[{}] [{}] [{}] {}\n", timestamp, tag, label, message);
}
} // namespace pmon::lin::util::log
