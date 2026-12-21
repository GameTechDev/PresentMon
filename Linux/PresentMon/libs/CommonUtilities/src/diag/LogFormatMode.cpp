// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <CommonUtilities/diag/LogFormatMode.h>

#include <algorithm>
#include <cctype>
#include <optional>
#include <string>
#include <string_view>

namespace pmon::lin::util::diag {
using namespace std::string_literals;

std::optional<LogFormatMode> ParseLogFormatMode(const std::string_view token)
{
	if (token.empty()) {
		return std::nullopt;
	}
	std::string lower(token);
	std::ranges::transform(lower, lower.begin(), [](unsigned char ch) { return (char)std::tolower(ch); });
	if (lower == "text"s) {
		return LogFormatMode::Text;
	}
	if (lower == "jsonl"s) {
		return LogFormatMode::Jsonl;
	}
	return std::nullopt;
}
} // namespace pmon::lin::util::diag
