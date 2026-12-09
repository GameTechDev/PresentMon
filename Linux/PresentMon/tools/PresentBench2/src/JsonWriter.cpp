// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <PresentBench2/JsonWriter.h>

#include <format>
#include <sstream>

namespace pmon::lin::pb2 {
namespace {
/// Quotes and escapes a JSON object key.
[[nodiscard]] std::string QuoteKey_(const std::string& key) { return std::format("\"{}\"", JsonEscape(key)); }
} // namespace

std::string JsonEscape(const std::string& value)
{
	std::string out;
	out.reserve(value.size() + 8);
	for (const char ch : value) {
		switch (ch) {
		case '"':
			out += "\\\"";
			break;
		case '\\':
			out += "\\\\";
			break;
		case '\b':
			out += "\\b";
			break;
		case '\f':
			out += "\\f";
			break;
		case '\n':
			out += "\\n";
			break;
		case '\r':
			out += "\\r";
			break;
		case '\t':
			out += "\\t";
			break;
		default:
			if ((unsigned char)ch < 0x20) {
				out += std::format("\\u{:04x}", (unsigned)(unsigned char)ch);
			} else {
				out.push_back(ch);
			}
			break;
		}
	}
	return out;
}

void JsonObject::SetString(const std::string& key, const std::string& value)
{
	fields_.emplace_back(key, std::format("\"{}\"", JsonEscape(value)));
}

void JsonObject::SetBool(const std::string& key, bool value) { fields_.emplace_back(key, value ? "true" : "false"); }

void JsonObject::SetInt(const std::string& key, int64_t value) { fields_.emplace_back(key, std::to_string(value)); }

void JsonObject::SetUInt(const std::string& key, uint64_t value) { fields_.emplace_back(key, std::to_string(value)); }

void JsonObject::SetDouble(const std::string& key, double value)
{
	fields_.emplace_back(key, std::format("{}", value));
}

void JsonObject::SetRaw(const std::string& key, const std::string& rawJson) { fields_.emplace_back(key, rawJson); }

void JsonObject::SetArray(const std::string& key, const std::vector<std::string>& elements)
{
	std::ostringstream oss;
	oss << '[';
	for (size_t i = 0; i < elements.size(); ++i) {
		if (i > 0) {
			oss << ',';
		}
		oss << elements[i];
	}
	oss << ']';
	fields_.emplace_back(key, oss.str());
}

std::string JsonObject::Str() const
{
	std::ostringstream oss;
	oss << '{';
	for (size_t i = 0; i < fields_.size(); ++i) {
		if (i > 0) {
			oss << ',';
		}
		oss << QuoteKey_(fields_[i].first) << ':' << fields_[i].second;
	}
	oss << '}';
	return oss.str();
}
} // namespace pmon::lin::pb2
