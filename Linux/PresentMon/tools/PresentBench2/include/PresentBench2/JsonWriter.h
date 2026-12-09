// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace pmon::lin::pb2 {
/// Minimal flat JSON object builder for status/result/capabilities output.
class JsonObject
{
public:
	/// Adds a JSON string field with escaping.
	void SetString(const std::string& key, const std::string& value);
	/// Adds a JSON boolean field.
	void SetBool(const std::string& key, bool value);
	/// Adds a JSON integer field.
	void SetInt(const std::string& key, int64_t value);
	/// Adds a JSON unsigned integer field.
	void SetUInt(const std::string& key, uint64_t value);
	/// Adds a JSON floating-point field.
	void SetDouble(const std::string& key, double value);
	/// Adds a nested object field (already-serialized JSON object text).
	void SetRaw(const std::string& key, const std::string& rawJson);
	/// Adds a JSON array field of already-serialized element texts.
	void SetArray(const std::string& key, const std::vector<std::string>& elements);
	/// Serializes the object to a compact JSON string.
	[[nodiscard]] std::string Str() const;
private:
	/// Ordered serialized fields retained until Str builds the complete object.
	std::vector<std::pair<std::string, std::string>> fields_;
};

/// Escapes a string for JSON string literals.
[[nodiscard]] std::string JsonEscape(const std::string& value);
} // namespace pmon::lin::pb2
