// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <CommonUtilities/log/LogLevel.h>

#include <string>

namespace pmon::lin::util::log {
/// Tag string in formatted PMON console log lines.
inline constexpr const char* kPmonTag = "PMON";
/// Tag string in formatted Vulkan layer (PMVL) log lines.
inline constexpr const char* kPmvlTag = "PMVL";
/// Tag string in formatted PresentBench2 (PB2) log lines.
inline constexpr const char* kPb2Tag = "PB2";

/// spdlog pattern for stderr console logging; keep in sync with `FormatLogLine` layout.
inline constexpr const char* kSpdlogConsolePatternPmon = "[%Y-%m-%d %H:%M:%S.%e] [PMON] [%^%l%$] %v";

/// ANSI highlight for the `[PMON]` tag (distinct from level coloring).
inline constexpr const char* kAnsiPmonTagColor = "\033[34m\033[1m";
/// ANSI highlight for the `[PMVL]` tag (distinct from level coloring).
inline constexpr const char* kAnsiPmvlTagColor = "\033[35m\033[1m";
/// ANSI highlight for the `[PB2]` tag (orange, distinct from the PMON and PMVL tag colors).
inline constexpr const char* kAnsiPb2TagColor = "\033[38;5;208m\033[1m";

/// spdlog pattern for the Vulkan layer logger on stderr (`VLAY`); keep in sync with `FormatLogLine` + `kPmvlTag`.
inline constexpr const char* kSpdlogVlayPatternPmvl = "[%Y-%m-%d %H:%M:%S.%e] %^[PMVL] [%l]%$ %v";
/// Plain pattern for PMVL file sinks (no ANSI).
inline constexpr const char* kSpdlogVlayPatternPmvlPlain = "[%Y-%m-%d %H:%M:%S.%e] [PMVL] [%l] %v";

/// Lowercase level name for formatted log lines.
[[nodiscard]] const char* LevelLabel(Level level);

/// Numeric ordering for level filtering (trace=0 … error=4).
[[nodiscard]] int LevelRank(Level level);

/// Local wall-clock timestamp matching spdlog `%Y-%m-%d %H:%M:%S.%e`.
[[nodiscard]] std::string FormatLogTimestamp();

/// One log record: `[timestamp] [tag] [level] message` (ANSI on level when `ansiColors`).
[[nodiscard]] std::string FormatLogLine(const std::string& tag, Level level, const std::string& message,
										bool ansiColors);
} // namespace pmon::lin::util::log
