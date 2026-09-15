// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <cstdint>
#include <optional>
#include <string>

namespace pmon::lin::util::log {
/// Application log severity (maps to spdlog levels).
enum class Level : std::uint8_t
{
	Trace,
	Debug,
	Info,
	Warn,
	Error
};

/// Parses a log level name from CLI or environment text; returns nullopt when unrecognized.
[[nodiscard]] std::optional<Level> ParseLevel(const std::string& token);

/// ANSI reset sequence appended after colored log levels.
inline constexpr const char* kAnsiReset = "\033[m";

/// ANSI foreground SGR for a log level (aligned with spdlog ansicolor_sink defaults).
[[nodiscard]] const char* AnsiColorForLevel(Level level);

/// True when ANSI colors should be used for log output on the given open file descriptor.
[[nodiscard]] bool ShouldUseAnsiColorsForFd(int fd);
} // namespace pmon::lin::util::log
