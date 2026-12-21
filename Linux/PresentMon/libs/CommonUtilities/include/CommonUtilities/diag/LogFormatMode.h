// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <optional>
#include <string_view>

namespace pmon::lin::util::diag {
/// Recorder/layer structured log output mode.
enum class LogFormatMode
{
	Text,
	Jsonl,
};

/// Parses `text` or `jsonl` (case-insensitive); empty returns nullopt.
[[nodiscard]] std::optional<LogFormatMode> ParseLogFormatMode(std::string_view token);
} // namespace pmon::lin::util::diag
