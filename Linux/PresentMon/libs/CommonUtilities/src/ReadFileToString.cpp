// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <CommonUtilities/ReadFileToString.h>

#include <fstream>
#include <sstream>
#include <string>

namespace pmon::lin::util {
std::string ReadFileToString(const std::string& path)
{
	std::ifstream file{path};
	if (!file) {
		return {};
	}
	std::ostringstream buffer;
	buffer << file.rdbuf();
	return buffer.str();
}
} // namespace pmon::lin::util
