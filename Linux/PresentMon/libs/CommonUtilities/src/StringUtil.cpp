// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <CommonUtilities/StringUtil.h>

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <string>

namespace pmon::lin::util {
bool EqualsIgnoreCase(const std::string& a, const std::string& b)
{
	return a.size() == b.size() && std::ranges::equal(a, b, [](const char ca, const char cb) {
			   return std::tolower(static_cast<unsigned char>(ca)) == std::tolower(static_cast<unsigned char>(cb));
		   });
}

std::string Trim(const std::string& value)
{
	std::size_t begin = 0;
	while (begin < value.size() && std::isspace(static_cast<unsigned char>(value[begin])) != 0) {
		++begin;
	}
	std::size_t end = value.size();
	while (end > begin && std::isspace(static_cast<unsigned char>(value[end - 1])) != 0) {
		--end;
	}
	return value.substr(begin, end - begin);
}
} // namespace pmon::lin::util
