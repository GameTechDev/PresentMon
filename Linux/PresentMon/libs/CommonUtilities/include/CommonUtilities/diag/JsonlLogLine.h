// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <CommonUtilities/log/LogLevel.h>

#include <cstdint>
#include <string>
#include <string_view>

namespace pmon::lin::util::diag {
class LogFields;

/// Identity and payload of one structured log line.
struct JsonlLogRecord
{
	log::Level level = log::Level::Info;
	/// Emitting side: "recorder" or "framework".
	std::string_view component{};
	/// Stable event code (see EventCodes.h); empty for plain messages.
	std::string_view eventCode{};
	std::string_view message{};
	/// Optional typed fields, emitted as a nested `"fields"` object.
	const LogFields* fields = nullptr;
	uint32_t pid = 0;
	uint32_t tid = 0;
};

/// Hand-formats one JSONL line (no JSON library, so the injected framework can use it):
/// `{"ts":"<UTC ISO-8601
/// ms>Z","mono_ns":<CLOCK_MONOTONIC>,"severity","component","event","message","pid","tid"[,"fields":{...}]}`. `mono_ns`
/// shares the clock domain of capture present timestamps, so recorder and layer lines can be ordered against each other and
/// against frames.
[[nodiscard]] std::string FormatJsonlLogLine(const JsonlLogRecord& record);

/// Text-mode suffix for an event: ` [event k=v ...]`, or empty when there is neither a code nor fields.
[[nodiscard]] std::string FormatTextEventSuffix(std::string_view eventCode, const LogFields* fields);
} // namespace pmon::lin::util::diag
