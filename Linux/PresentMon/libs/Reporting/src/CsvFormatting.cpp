// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Reporting/CsvFormatting.h>

#include <Measurement/StreamEvent.h>
#include <Measurement/StreamValueFormat.h>

#include <filesystem>
#include <iomanip>
#include <optional>
#include <sstream>
#include <string>
#include <system_error>

namespace fs = std::filesystem;

namespace pmon::lin::rpt {
namespace msr = pmon::lin::msr;

void AppendOptionalDouble(std::ostringstream& oss, const std::optional<double>& value, int precision)
{
	if (value) {
		oss << std::fixed << std::setprecision(precision) << *value;
	}
}

std::optional<double> BytesToGib(const std::optional<double>& bytes)
{
	if (!bytes) {
		return std::nullopt;
	}
	return msr::ApplyUnitScale(*bytes, msr::PhysicalUnit::Byte, msr::UnitScale{},
							   msr::UnitScale{.prefix = msr::ScalePrefix::Gibi});
}

std::optional<msr::StreamPayload> LookupFrameValue(const agg::FrameRecord& frame, const msr::StreamId streamId)
{
	const auto frameIt = frame.frameFields.find(streamId);
	if (frameIt != frame.frameFields.end()) {
		return frameIt->second;
	}
	const auto it = frame.associatedMetrics.find(streamId);
	if (it == frame.associatedMetrics.end()) {
		return std::nullopt;
	}
	return it->second;
}

std::optional<double> LookupFrameMetric(const agg::FrameRecord& frame, const msr::StreamId streamId)
{
	if (const std::optional<msr::StreamPayload> value = LookupFrameValue(frame, streamId)) {
		return msr::StreamPayloadAsDouble(*value);
	}
	return std::nullopt;
}

void AppendStreamPayloadCsvCell(std::ostringstream& oss, const msr::StreamPayload& value,
								const msr::StreamValueFormat& format)
{
	msr::AppendExportCsvField(oss, value, format);
}

std::string FormatSwapChainAddress(const uint64_t swapchainHandle)
{
	std::ostringstream oss;
	oss << "0x" << std::uppercase << std::hex << swapchainHandle;
	return oss.str();
}

std::string PathForLogMessage(const std::string& path)
{
	std::error_code ec;
	const fs::path absolute = fs::absolute(path, ec);
	if (ec) {
		return std::string(path);
	}
	const fs::path canonical = fs::weakly_canonical(absolute, ec);
	if (!ec) {
		return canonical.string();
	}
	return absolute.string();
}
} // namespace pmon::lin::rpt
