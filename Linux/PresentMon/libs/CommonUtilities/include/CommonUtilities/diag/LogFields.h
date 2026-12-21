// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <concepts>
#include <cstdint>
#include <string>
#include <string_view>
#include <type_traits>

namespace pmon::lin::util::diag {
/// Typed key/value fields attached to a structured log event. Builds the JSON object body and the
/// `key=value` text rendering together so text and JSONL logs carry the same data. Keys must be
/// identifier-like (no escaping is applied to keys); values are escaped.
class LogFields
{
public:
	LogFields& Add(std::string_view key, std::string_view value);
	LogFields& Add(std::string_view key, const char* value) { return Add(key, std::string_view(value)); }
	LogFields& Add(std::string_view key, const std::string& value) { return Add(key, std::string_view(value)); }
	LogFields& Add(std::string_view key, bool value);
	LogFields& Add(std::string_view key, double value);
	template <std::integral T>
		requires(!std::same_as<T, bool>)
	LogFields& Add(std::string_view key, T value)
	{
		if constexpr (std::is_signed_v<T>) {
			return AddRaw_(key, std::to_string((int64_t)value));
		} else {
			return AddRaw_(key, std::to_string((uint64_t)value));
		}
	}
	/// Adds a pre-rendered JSON value (object or array) verbatim; the caller guarantees it is valid JSON.
	/// The text rendering carries the same JSON.
	LogFields& AddJson(std::string_view key, const std::string& json) { return AddRaw_(key, json); }

	/// JSON object body (`"k":v,...`) without braces; empty when no fields were added.
	[[nodiscard]] const std::string& JsonBody() const { return json_; }
	/// Space-separated `k=v` pairs; empty when no fields were added.
	[[nodiscard]] const std::string& Text() const { return text_; }
	[[nodiscard]] bool Empty() const { return json_.empty(); }
private:
	/// Appends a member whose JSON and text renderings are both `rendered` (numbers, booleans).
	LogFields& AddRaw_(std::string_view key, const std::string& rendered);
	void AppendKey_(std::string_view key);

	/// Accumulated JSON object body.
	std::string json_;
	/// Accumulated text rendering.
	std::string text_;
};

/// Appends `text` to `out` as a JSON string body (no surrounding quotes): quotes, backslashes, and
/// control characters are escaped.
void AppendJsonEscaped(std::string& out, std::string_view text);
} // namespace pmon::lin::util::diag
