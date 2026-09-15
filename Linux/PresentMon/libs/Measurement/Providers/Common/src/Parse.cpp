// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "Parse.h"

#include <charconv>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <sstream>
#include <string>
#include <system_error>

namespace pmon::lin::pcom {
namespace {
/// Parses one unsigned integer token with leading whitespace skipped.
[[nodiscard]] std::optional<uint64_t> ParseUint64Token(const std::string& token)
{
	std::size_t begin = 0;
	while (begin < token.size() && std::isspace(static_cast<unsigned char>(token[begin])) != 0) {
		++begin;
	}
	uint64_t value = 0;
	const auto* dataBegin = token.data() + begin;
	const auto* dataEnd = token.data() + token.size();
	const auto result = std::from_chars(dataBegin, dataEnd, value);
	if (result.ec != std::errc{} || result.ptr == dataBegin) {
		return std::nullopt;
	}
	return value;
}

/// Walks newline-delimited proc-style lines without copying the full buffer.
template <typename LineHandler>
void ForEachLine(const std::string& content, LineHandler&& handler)
{
	std::size_t start = 0;
	while (start <= content.size()) {
		const std::size_t newline = content.find('\n', start);
		if (newline == std::string::npos) {
			if (!handler(content.substr(start))) {
				return;
			}
			break;
		}
		if (!handler(content.substr(start, newline - start))) {
			return;
		}
		start = newline + 1;
	}
}
} // namespace

std::optional<CpuJiffies> ParseProcStatAggregateCpu(const std::string& content)
{
	std::istringstream stream{content};
	std::string label;
	if (!(stream >> label) || label != "cpu") {
		return std::nullopt;
	}
	CpuJiffies jiffies{};
	if (!(stream >> jiffies.user >> jiffies.nice >> jiffies.system >> jiffies.idle >> jiffies.iowait >> jiffies.irq >>
		  jiffies.softirq >> jiffies.steal)) {
		return std::nullopt;
	}
	return jiffies;
}

std::optional<uint64_t> ParseMeminfoKbValue(const std::string& content, const std::string& key)
{
	std::optional<uint64_t> found;
	ForEachLine(content, [&](const std::string& line) {
		if (!line.starts_with(key)) {
			return true;
		}
		const auto colon = line.find(':');
		if (colon == std::string::npos) {
			found = std::nullopt;
			return false;
		}
		found = ParseUint64Token(line.substr(colon + 1));
		return false;
	});
	return found;
}

std::optional<uint64_t> ParseFdinfoMemoryBytes(const std::string& value)
{
	std::string remainder = value;
	std::size_t index = 0;
	while (index < remainder.size() && std::isspace(static_cast<unsigned char>(remainder[index])) != 0) {
		++index;
	}
	if (index >= remainder.size()) {
		return std::nullopt;
	}
	remainder.erase(0, index);

	auto parseNumber = [&remainder]() -> std::optional<double> {
		double number = 0.0;
		const auto* begin = remainder.data();
		const auto* end = remainder.data() + remainder.size();
		const auto result = std::from_chars(begin, end, number);
		if (result.ec != std::errc{} || result.ptr == begin) {
			return std::nullopt;
		}
		remainder.erase(0, static_cast<std::size_t>(result.ptr - begin));
		return number;
	};

	const auto number = parseNumber();
	if (!number) {
		return std::nullopt;
	}

	while (!remainder.empty() && std::isspace(static_cast<unsigned char>(remainder.front())) != 0) {
		remainder.erase(remainder.begin());
	}

	double multiplier = 1.0;
	if (remainder.starts_with("KiB")) {
		multiplier = 1024.0;
	} else if (remainder.starts_with("MiB")) {
		multiplier = 1024.0 * 1024.0;
	} else if (remainder.starts_with("GiB")) {
		multiplier = 1024.0 * 1024.0 * 1024.0;
	} else if (remainder.starts_with("kB")) {
		multiplier = 1024.0;
	} else if (remainder.starts_with("MB")) {
		multiplier = 1024.0 * 1024.0;
	} else if (remainder.starts_with("GB")) {
		multiplier = 1024.0 * 1024.0 * 1024.0;
	}

	return static_cast<uint64_t>(*number * multiplier);
}

std::optional<uint64_t> ParseUint64Field(const std::string& text) { return ParseUint64Token(text); }

std::optional<uint64_t> ParseProcStatusVmRssKb(const std::string& content)
{
	const std::string needle = "VmRSS:";
	std::optional<uint64_t> found;
	ForEachLine(content, [&](const std::string& line) {
		if (!line.starts_with(needle)) {
			return true;
		}
		const auto colon = line.find(':');
		if (colon == std::string::npos) {
			found = std::nullopt;
			return false;
		}
		found = ParseUint64Token(line.substr(colon + 1));
		return false;
	});
	return found;
}

std::optional<double> ParseCpuinfoAvgMhz(const std::string& content)
{
	const std::string key = "cpu MHz";
	double sum = 0.0;
	std::size_t count = 0;
	ForEachLine(content, [&](const std::string& line) {
		if (!line.starts_with(key)) {
			return true;
		}
		const auto colon = line.find(':');
		if (colon == std::string::npos) {
			return true;
		}
		const auto mhz = ParseUint64Token(line.substr(colon + 1));
		if (mhz) {
			sum += static_cast<double>(*mhz);
			++count;
		}
		return true;
	});
	if (count == 0) {
		return std::nullopt;
	}
	return sum / static_cast<double>(count);
}
} // namespace pmon::lin::pcom
