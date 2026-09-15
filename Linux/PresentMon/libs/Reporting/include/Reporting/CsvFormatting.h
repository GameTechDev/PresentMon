// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Aggregation/FrameRecord.h>
#include <Measurement/StreamEvent.h>
#include <Measurement/StreamValueFormat.h>

#include <optional>
#include <sstream>
#include <string>

namespace pmon::lin::rpt {
constexpr double kBytesPerGib = 1024.0 * 1024.0 * 1024.0;

void AppendOptionalDouble(std::ostringstream& oss, const std::optional<double>& value, int precision = 3);

[[nodiscard]] std::optional<double> BytesToGib(const std::optional<double>& bytes);

[[nodiscard]] std::string FormatSwapChainAddress(uint64_t swapchainHandle);

[[nodiscard]] std::optional<double> LookupFrameMetric(const agg::FrameRecord& frame, pmon::lin::msr::StreamId streamId);

[[nodiscard]] std::optional<pmon::lin::msr::StreamPayload> LookupFrameValue(const agg::FrameRecord& frame,
																			pmon::lin::msr::StreamId streamId);

void AppendStreamPayloadCsvCell(std::ostringstream& oss, const pmon::lin::msr::StreamPayload& value,
								const pmon::lin::msr::StreamValueFormat& format);

[[nodiscard]] std::string PathForLogMessage(const std::string& path);
} // namespace pmon::lin::rpt
