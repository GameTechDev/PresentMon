// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Reporting/SessionReportWriter.h>

#include <Aggregation/SegmentSummary.h>
#include <Measurement/StreamValueFormat.h>

#include <fstream>
#include <format>
#include <iomanip>
#include <ios>
#include <ostream>
#include <spdlog/spdlog.h>
#include <sstream>
#include <string>

namespace pmon::lin::rpt {
namespace agg = pmon::lin::agg;
namespace msr = pmon::lin::msr;

namespace {
std::string FormatMs(const double ms) { return std::format("{:.3f}", ms); }

[[nodiscard]] const msr::StreamValueFormat* ValueFormatForCatalog_(const agg::SegmentSummary& summary,
																   const std::string& catalogId)
{
	for (const auto& [streamId, id] : summary.catalogByStreamId) {
		if (id != catalogId) {
			continue;
		}
		const auto it = summary.valueFormatByStreamId.find(streamId);
		if (it != summary.valueFormatByStreamId.end()) {
			return &it->second;
		}
		return nullptr;
	}
	return nullptr;
}

[[nodiscard]] msr::StreamValueFormat RenderFormat_(const msr::StreamValueFormat* format)
{
	const msr::StreamValueFormat base = format != nullptr ? *format : msr::StreamValueFormat{};
	msr::StreamValueFormat render = base;
	if (base.displayScale.prefix != msr::ScalePrefix::None) {
		render.exportScale = base.displayScale;
	}
	return render;
}

void AppendAvgMaxLines(std::ostringstream& oss, const std::string& labelPrefix, const agg::SegmentSummary& summary,
					   const std::string& catalogId)
{
	const agg::StreamStats* stats = agg::LookupStreamStats(summary, catalogId);
	if (stats == nullptr) {
		return;
	}
	const msr::StreamValueFormat renderFormat = RenderFormat_(ValueFormatForCatalog_(summary, catalogId));
	if (stats->mean) {
		oss << "  " << labelPrefix << "_avg: ";
		msr::AppendExportMagnitude(oss, *stats->mean, renderFormat);
		oss << '\n';
	}
	if (stats->max) {
		oss << "  " << labelPrefix << "_max: ";
		msr::AppendExportMagnitude(oss, *stats->max, renderFormat);
		oss << '\n';
	}
}
} // namespace

std::string FormatSessionReport(const agg::SegmentSummary& summary)
{
	std::ostringstream oss;
	if (!summary.context.errorMessage.empty()) {
		oss << "error: " << summary.context.errorMessage << '\n';
		return oss.str();
	}

	const std::size_t frameCount = agg::PresentFrameCount(summary);
	const double wallSeconds = summary.context.segmentWallSeconds;
	oss << "PresentMon-Linux capture summary\n";
	oss << "  frames:              " << frameCount << '\n';
	oss << "  session_seconds:     " << std::fixed << std::setprecision(3) << wallSeconds << '\n';
	if (wallSeconds > 0.0 && frameCount > 0) {
		oss << "  fps_avg:             " << std::fixed << std::setprecision(2)
			<< static_cast<double>(frameCount) / wallSeconds << " (presents / session wall)\n";
	}
	if (const agg::StreamStats* frametime = agg::LookupStreamStats(summary, "#presented_frame_time")) {
		if (frametime->mean) {
			oss << "  frametime_ms_avg:    " << FormatMs(*frametime->mean) << '\n';
		}
		if (frametime->min) {
			oss << "  frametime_ms_min:    " << FormatMs(*frametime->min) << '\n';
		}
		if (frametime->max) {
			oss << "  frametime_ms_max:    " << FormatMs(*frametime->max) << '\n';
		}
	}
	AppendAvgMaxLines(oss, "cpu_util_pct", summary, "#cpu_util_percent");
	AppendAvgMaxLines(oss, "cpu_power_w", summary, "#cpu_package_power_w");
	AppendAvgMaxLines(oss, "gpu_util_pct", summary, "#gpu_util_percent");
	AppendAvgMaxLines(oss, "gpu_power_w", summary, "#gpu_power_w");
	AppendAvgMaxLines(oss, "vram_bytes", summary, "#vram_used_bytes");
	AppendAvgMaxLines(oss, "cpu_temp_c", summary, "#cpu_temp_celsius");
	AppendAvgMaxLines(oss, "gpu_temp_c", summary, "#gpu_temp_celsius");
	return oss.str();
}

void WriteSessionReport(const agg::SegmentSummary& summary, const ReportOptions& options, std::ostream& out)
{
	const auto text = FormatSessionReport(summary);
	if (options.outputPath) {
		spdlog::info("writing summary report to '{}'", *options.outputPath);
		std::ofstream file(*options.outputPath);
		file << text;
	} else {
		spdlog::debug("summary report to stdout only (no output path)");
	}
	out << text;
}
} // namespace pmon::lin::rpt
