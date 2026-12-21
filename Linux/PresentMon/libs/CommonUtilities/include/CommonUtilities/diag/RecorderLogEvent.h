// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <CommonUtilities/diag/LogFields.h>
#include <CommonUtilities/log/LogLevel.h>

#include <format>
#include <string>
#include <string_view>
#include <utility>

namespace pmon::lin::util::diag {
/// Event context the console formatter attaches to the record being logged on this thread.
struct ActiveLogEvent
{
	std::string_view code{};
	const LogFields* fields = nullptr;
};

/// Event attached to the spdlog record currently being formatted on this thread, or nullptr for plain logs.
[[nodiscard]] const ActiveLogEvent* CurrentRecorderLogEvent();
/// True when the default recorder logger would emit `level`.
[[nodiscard]] bool RecorderLogEnabled(log::Level level);
/// Logs `message` through the default recorder logger with `code` and `fields` attached.
void WriteRecorderLogEvent(log::Level level, std::string_view code, const LogFields& fields, const std::string& message);

/// Recorder structured event: JSONL output carries `event` and nested `fields`; text output appends
/// ` [code k=v ...]` to the message. Formatting is skipped when the level is filtered out.
template <typename... Args>
void LogEvent(const log::Level level, const std::string_view code, const LogFields& fields,
			  std::format_string<Args...> fmt, Args&&... args)
{
	if (!RecorderLogEnabled(level)) {
		return;
	}
	WriteRecorderLogEvent(level, code, fields, std::format(fmt, std::forward<Args>(args)...));
}
} // namespace pmon::lin::util::diag
