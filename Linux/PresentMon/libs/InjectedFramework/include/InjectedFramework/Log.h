// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <CommonUtilities/diag/LogFields.h>
#include <CommonUtilities/log/LogLevel.h>

#include <format>
#include <string>
#include <string_view>

namespace pmon::lin::ifr {
/// Component token of every injected framework log line (JSONL `component`).
inline constexpr const char* kLogComponent = "framework";

/// Writes one formatted log line to the injected framework's isolated-env logger sink.
void WriteFormattedLine(util::log::Level level, const std::string& message);
/// Writes one structured event line: JSONL carries `event` and nested `fields`; text appends ` [code k=v ...]`.
void WriteFormattedEvent(util::log::Level level, std::string_view code, const util::diag::LogFields& fields,
						 const std::string& message);
/// True when the injected framework logger would emit `level` (lets callers skip building fields).
[[nodiscard]] bool LogEnabled(util::log::Level level);

/// Formats and writes one injected framework log line at the given level.
template <typename... Args>
void Log(util::log::Level level, std::format_string<Args...> fmt, Args&&... args)
{
	WriteFormattedLine(level, std::format(fmt, std::forward<Args>(args)...));
}

/// Formats and writes one structured injected framework event (stable `code` from CommonUtilities/diag/EventCodes.h).
template <typename... Args>
void LogEvent(util::log::Level level, std::string_view code, const util::diag::LogFields& fields,
			  std::format_string<Args...> fmt, Args&&... args)
{
	if (!LogEnabled(level)) {
		return;
	}
	WriteFormattedEvent(level, code, fields, std::format(fmt, std::forward<Args>(args)...));
}
} // namespace pmon::lin::ifr
