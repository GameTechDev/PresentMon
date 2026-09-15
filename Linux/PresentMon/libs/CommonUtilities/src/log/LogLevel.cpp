// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <CommonUtilities/log/LogLevel.h>
#include <CommonUtilities/StringUtil.h>

#include <cstdlib>
#include <optional>
#include <string>
#include <utility>
#include <unistd.h>

namespace pmon::lin::util::log {
std::optional<Level> ParseLevel(const std::string& token)
{
	if (token.empty()) {
		return std::nullopt;
	}
	if (EqualsIgnoreCase(token, "trace")) {
		return Level::Trace;
	}
	if (EqualsIgnoreCase(token, "debug")) {
		return Level::Debug;
	}
	if (EqualsIgnoreCase(token, "info")) {
		return Level::Info;
	}
	if (EqualsIgnoreCase(token, "warn")) {
		return Level::Warn;
	}
	if (EqualsIgnoreCase(token, "error")) {
		return Level::Error;
	}
	return std::nullopt;
}

const char* AnsiColorForLevel(const Level level)
{
	switch (level) {
	case Level::Trace:
		return "\033[37m";
	case Level::Debug:
		return "\033[36m";
	case Level::Info:
		return "\033[32m";
	case Level::Warn:
		return "\033[33m\033[1m";
	case Level::Error:
		return "\033[31m\033[1m";
	}
	std::unreachable();
}

bool ShouldUseAnsiColorsForFd(const int fd)
{
	if (const char* noColor = ::getenv("NO_COLOR"); noColor != nullptr && noColor[0] != '\0') {
		return false;
	}
	if (const char* forceColor = ::getenv("FORCE_COLOR");
		forceColor != nullptr && forceColor[0] != '\0' && forceColor[0] != '0') {
		return true;
	}
	if (const char* cliForce = ::getenv("CLICOLOR_FORCE");
		cliForce != nullptr && cliForce[0] != '\0' && cliForce[0] != '0') {
		return true;
	}
	if (fd < 0) {
		return false;
	}
	if (!isatty(fd)) {
		return false;
	}
	return true;
}
} // namespace pmon::lin::util::log
