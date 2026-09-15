// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Aggregation/FrameRecord.h>

#include <optional>
#include <span>
#include <sstream>
#include <string_view>

namespace pmon::lin::rpt {
constexpr double kBytesPerGib = 1024.0 * 1024.0 * 1024.0;

struct FrameTelemetryColumnSpec
{
	std::string_view catalogId;
	bool convertBytesToGib = false;
	int precision = 3;
};

[[nodiscard]] std::span<const FrameTelemetryColumnSpec> FrameTelemetryColumnSpecs();

[[nodiscard]] std::optional<double> BytesToGib(const std::optional<double>& bytes);

[[nodiscard]] std::optional<double> LookupFrameMetric(const agg::FrameRecord& frame, pmon::lin::msr::StreamId streamId);
void AppendFrameTelemetryColumns(std::ostringstream& oss, const agg::FrameRecord& frame);
} // namespace pmon::lin::rpt
