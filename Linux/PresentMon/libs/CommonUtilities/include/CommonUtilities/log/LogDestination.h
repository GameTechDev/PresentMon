// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <string>

namespace pmon::lin::util::log {
/// Where PMON-family loggers emit output (env string or default).
enum class LogDestination
{
	Disabled,
	Stderr,
	File
};

/// Maps an env token to a destination; empty or off/none yields Disabled, unknown tokens imply File path.
[[nodiscard]] LogDestination ParseLogDestination(const std::string& value);

/// True when the token means logging is explicitly disabled (empty, off, none).
[[nodiscard]] bool LogDestinationDisabled(const std::string& value);
} // namespace pmon::lin::util::log
