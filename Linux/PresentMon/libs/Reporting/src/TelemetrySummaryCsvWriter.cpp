// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Reporting/TelemetrySummaryCsvWriter.h>

#include <Measurement/StreamValueFormat.h>

#include <fstream>
#include <format>
#include <optional>
#include <ostream>
#include <sstream>
#include <string>

namespace pmon::lin::rpt {
namespace agg = pmon::lin::agg;
namespace msr = pmon::lin::msr;

namespace {
std::string PercentileFractionCsvColumn(const double fraction)
{
	return std::format("percentile_{:.0f}", fraction * 100.0);
}

[[nodiscard]] msr::StreamValueFormat FormatForStream_(const agg::SegmentSummary& summary, const msr::StreamId streamId)
{
	const auto it = summary.valueFormatByStreamId.find(streamId);
	if (it != summary.valueFormatByStreamId.end()) {
		return it->second;
	}
	return msr::StreamValueFormat{};
}

[[nodiscard]] double ExportMagnitude_(const double magnitude, const msr::StreamValueFormat& format)
{
	if (format.unit == msr::PhysicalUnit::Byte) {
		return msr::EncodeByteCountForFormat(magnitude, format);
	}
	return magnitude;
}

void AppendMetricRow(std::ostringstream& oss, const std::string& name, const agg::StreamStats& stats,
					 const msr::StreamValueFormat& format)
{
	if (stats.sampleCount == 0) {
		return;
	}
	oss << name << ',';
	if (stats.mean) {
		msr::AppendExportMagnitude(oss, ExportMagnitude_(*stats.mean, format), format);
	}
	oss << ',';
	if (stats.max) {
		msr::AppendExportMagnitude(oss, ExportMagnitude_(*stats.max, format), format);
	}
	for (const double fraction : agg::StreamStatsPercentileFractions()) {
		oss << ',';
		const auto it = stats.percentiles.find(fraction);
		if (it != stats.percentiles.end()) {
			msr::AppendExportMagnitude(oss, ExportMagnitude_(it->second, format), format);
		}
	}
	oss << '\n';
}
} // namespace

std::string FormatTelemetrySummaryCsv(const agg::SegmentSummary& summary)
{
	if (!summary.context.errorMessage.empty()) {
		return {};
	}

	std::ostringstream oss;
	oss << "metric,mean,max";
	for (const double fraction : agg::StreamStatsPercentileFractions()) {
		oss << ',' << PercentileFractionCsvColumn(fraction);
	}
	oss << '\n';

	for (const auto& [streamId, catalogId] : summary.catalogByStreamId) {
		const auto statsIt = summary.byStream.find(streamId);
		if (statsIt == summary.byStream.end()) {
			continue;
		}
		const msr::StreamValueFormat format = FormatForStream_(summary, streamId);
		AppendMetricRow(oss, catalogId, statsIt->second, format);
	}

	return oss.str();
}

void WriteTelemetrySummaryCsv(const agg::SegmentSummary& summary, const TelemetrySummaryCsvOptions& options,
							  std::ostream* out)
{
	const auto text = FormatTelemetrySummaryCsv(summary);
	if (text.empty()) {
		return;
	}
	if (options.outputPath) {
		std::ofstream file(*options.outputPath);
		file << text;
	}
	if (out != nullptr) {
		*out << text;
	}
}
} // namespace pmon::lin::rpt
