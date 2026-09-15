// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Reporting/CaptureSegmentSummaryOutput.h>

#include <Aggregation/SegmentSummary.h>
#include <Reporting/SessionReportWriter.h>

#include <format>
#include <filesystem>
#include <spdlog/spdlog.h>

namespace fs = std::filesystem;
namespace pmon::lin::rpt {
namespace agg = pmon::lin::agg;
namespace {
[[nodiscard]] fs::path SummaryTxtPath_(const fs::path& outNameBase, const std::optional<unsigned> segmentIndex)
{
	const fs::path dir = outNameBase.parent_path();
	std::string name = outNameBase.stem().string();
	if (segmentIndex) {
		name += std::format("_{:03d}", *segmentIndex);
	}
	return fs::path(dir / name).string() + "_summary.txt";
}
} // namespace

void WriteCaptureSegmentSummary(const agg::SegmentSummary& summary, const CaptureSegmentSummaryOutputOptions& options,
								std::ostream& out)
{
	ReportOptions reportOpts{};
	if (options.writeSummaryFile) {
		reportOpts.outputPath = SummaryTxtPath_(options.outNameBase, options.segmentIndex).string();
	}
	WriteSessionReport(summary, reportOpts, out);

	spdlog::info("capture segment summary written: frames={} session_s={:.3f}", agg::PresentFrameCount(summary),
				 summary.context.segmentWallSeconds);
}
} // namespace pmon::lin::rpt
