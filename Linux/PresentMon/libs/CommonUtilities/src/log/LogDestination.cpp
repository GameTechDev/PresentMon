// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <CommonUtilities/log/LogDestination.h>
#include <CommonUtilities/StringUtil.h>
#include <string>

namespace pmon::lin::util::log {
LogDestination ParseLogDestination(const std::string& value)
{
	if (value.empty() || LogDestinationDisabled(value)) {
		return LogDestination::Disabled;
	}
	if (EqualsIgnoreCase(value, "stderr")) {
		return LogDestination::Stderr;
	}
	return LogDestination::File;
}

bool LogDestinationDisabled(const std::string& value)
{
	if (value.empty()) {
		return true;
	}
	return EqualsIgnoreCase(value, "off") || EqualsIgnoreCase(value, "none");
}
} // namespace pmon::lin::util::log
