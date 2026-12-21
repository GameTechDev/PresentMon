// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <CommonUtilities/diag/LogFields.h>

#include <cmath>
#include <cstdio>
#include <format>

namespace pmon::lin::util::diag {
void AppendJsonEscaped(std::string& out, const std::string_view text)
{
	for (const char ch : text) {
		switch (ch) {
		case '"':
			out += "\\\"";
			break;
		case '\\':
			out += "\\\\";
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
				char buf[8];
				std::snprintf(buf, sizeof(buf), "\\u%04x", (unsigned)(unsigned char)ch);
				out += buf;
			} else {
				out.push_back(ch);
			}
			break;
		}
	}
}

void LogFields::AppendKey_(const std::string_view key)
{
	if (!json_.empty()) {
		json_ += ',';
		text_ += ' ';
	}
	json_ += '"';
	json_ += key;
	json_ += "\":";
	text_ += key;
	text_ += '=';
}

LogFields& LogFields::AddRaw_(const std::string_view key, const std::string& rendered)
{
	AppendKey_(key);
	json_ += rendered;
	text_ += rendered;
	return *this;
}

LogFields& LogFields::Add(const std::string_view key, const std::string_view value)
{
	AppendKey_(key);
	json_ += '"';
	AppendJsonEscaped(json_, value);
	json_ += '"';
	const bool quoteText = value.empty() || value.find_first_of(" \t\"=") != std::string_view::npos;
	if (quoteText) {
		text_ += '"';
		AppendJsonEscaped(text_, value);
		text_ += '"';
	} else {
		text_ += value;
	}
	return *this;
}

LogFields& LogFields::Add(const std::string_view key, const bool value)
{
	return AddRaw_(key, value ? "true" : "false");
}

LogFields& LogFields::Add(const std::string_view key, const double value)
{
	// JSON has no NaN/Inf; emit null so consumers never see an unparseable line.
	return AddRaw_(key, std::isfinite(value) ? std::format("{}", value) : std::string("null"));
}
} // namespace pmon::lin::util::diag
