// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Reporting/CsvFormatting.h>

namespace pmon::lin::rpt {
std::optional<double> BytesToGib(const std::optional<double>& bytes)
{
	if (!bytes) {
		return std::nullopt;
	}
	return *bytes / kBytesPerGib;
}
} // namespace pmon::lin::rpt
