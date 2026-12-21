// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <CommonUtilities/diag/JsonlLogLine.h>

#include <CommonUtilities/MonotonicClock.h>
#include <CommonUtilities/diag/LogFields.h>
#include <CommonUtilities/log/LogFormat.h>

#include <ctime>
#include <format>
#include <string>
#include <string_view>

namespace pmon::lin::util::diag {
namespace {
[[nodiscard]] std::string UtcIsoTimestamp_()
{
	timespec now{};
	clock_gettime(CLOCK_REALTIME, &now);
	tm utc{};
	gmtime_r(&now.tv_sec, &utc);
	return std::format("{:04}-{:02}-{:02}T{:02}:{:02}:{:02}.{:03}Z", utc.tm_year + 1900, utc.tm_mon + 1, utc.tm_mday,
					   utc.tm_hour, utc.tm_min, utc.tm_sec, now.tv_nsec / 1'000'000);
}

void AppendStringMember_(std::string& out, const std::string_view key, const std::string_view value)
{
	out += ",\"";
	out += key;
	out += "\":\"";
	AppendJsonEscaped(out, value);
	out += '"';
}
} // namespace

std::string FormatJsonlLogLine(const JsonlLogRecord& record)
{
	std::string line;
	line.reserve(160 + record.message.size() + (record.fields != nullptr ? record.fields->JsonBody().size() : 0));
	line += "{\"ts\":\"";
	line += UtcIsoTimestamp_();
	line += "\",\"mono_ns\":";
	line += std::to_string(MonotonicNowNs());
	AppendStringMember_(line, "severity", log::LevelLabel(record.level));
	AppendStringMember_(line, "component", record.component);
	AppendStringMember_(line, "event", record.eventCode);
	AppendStringMember_(line, "message", record.message);
	line += std::format(",\"pid\":{},\"tid\":{}", record.pid, record.tid);
	if (record.fields != nullptr && !record.fields->Empty()) {
		line += ",\"fields\":{";
		line += record.fields->JsonBody();
		line += '}';
	}
	line += "}\n";
	return line;
}

std::string FormatTextEventSuffix(const std::string_view eventCode, const LogFields* fields)
{
	const bool hasFields = fields != nullptr && !fields->Empty();
	if (eventCode.empty() && !hasFields) {
		return {};
	}
	std::string out = " [";
	out += eventCode;
	if (hasFields) {
		if (!eventCode.empty()) {
			out += ' ';
		}
		out += fields->Text();
	}
	out += ']';
	return out;
}
} // namespace pmon::lin::util::diag
