// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Reporting/FrameCsvWriter.h>

#include <Reporting/CsvFormatting.h>

#include <Measurement/StreamCatalog.h>
#include <Measurement/StreamEvent.h>
#include <Measurement/StreamValueFormat.h>
#include <algorithm>
#include <cstddef>
#include <fstream>
#include <iomanip>
#include <ios>
#include <optional>
#include <ostream>
#include <spdlog/spdlog.h>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace pmon::lin::rpt {
namespace msr = pmon::lin::msr;

namespace {
constexpr std::string_view kMissingSampleCell_ = "NA";
constexpr std::string_view kPresentedFrameTimeCatalogId_ = "#presented_frame_time";

struct PlannedColumn_
{
	int exportOrdinal = 0;
	std::string catalogId;
	std::string header;
	std::optional<msr::StreamId> streamId;
	msr::StreamValueFormat valueFormat{};
};

void BuildPlannedColumns_(const CaptureSegmentFramePackage& framePackage, std::vector<PlannedColumn_>& out)
{
	out.clear();
	for (const msr::CatalogStreamEntry& leaf : framePackage.frameExportCatalog) {
		PlannedColumn_ column{leaf.exportOrdinal, leaf.catalogId, leaf.csvColumnName, std::nullopt, leaf.valueFormat};
		if (leaf.streamId) {
			column.streamId = *leaf.streamId;
		}
		out.push_back(std::move(column));
	}
	std::ranges::sort(
		out, [](const PlannedColumn_& a, const PlannedColumn_& b) { return a.exportOrdinal < b.exportOrdinal; });
}

[[nodiscard]] bool FrameHasStreamSample_(const agg::FrameRecord& frame, const msr::StreamId streamId)
{
	return LookupFrameValue(frame, streamId).has_value();
}

[[nodiscard]] std::optional<msr::StreamId> PresentedFrameTimeStreamId_(const std::vector<PlannedColumn_>& columns)
{
	for (const PlannedColumn_& column : columns) {
		if (column.catalogId == kPresentedFrameTimeCatalogId_ && column.streamId) {
			return column.streamId;
		}
	}
	return std::nullopt;
}

[[nodiscard]] bool ColumnHasAnySample_(const PlannedColumn_& column, const std::vector<const agg::FrameRecord*>& frames)
{
	if (!column.streamId) {
		return false;
	}
	for (const agg::FrameRecord* frame : frames) {
		if (FrameHasStreamSample_(*frame, *column.streamId)) {
			return true;
		}
	}
	return false;
}

/// Drops columns that never produced a sample on retained rows unless `--all-columns` is set.
/// Header-only captures (no retained frames) keep the planned catalog so an empty CSV file is still written.
void PruneUnsampledColumns_(std::vector<PlannedColumn_>& columns, const std::vector<const agg::FrameRecord*>& frames,
							const bool keepAllColumns)
{
	if (keepAllColumns || frames.empty()) {
		return;
	}
	std::erase_if(columns, [&](const PlannedColumn_& column) { return !ColumnHasAnySample_(column, frames); });
}

void AppendCatalogCell_(std::ostringstream& oss, const agg::FrameRecord& frame, const PlannedColumn_& column,
						const double sessionStartMs)
{
	if (!column.streamId) {
		oss << kMissingSampleCell_;
		return;
	}
	const std::optional<msr::StreamPayload> value = LookupFrameValue(frame, *column.streamId);
	if (!value) {
		oss << kMissingSampleCell_;
		return;
	}
	if (column.valueFormat.sessionRelativeTime) {
		if (const std::optional<double> scalar = msr::StreamPayloadAsDouble(*value)) {
			const double relativeMs = *scalar >= sessionStartMs ? *scalar - sessionStartMs : 0.0;
			// Stored present-start is milliseconds; TimeInSeconds exports seconds.
			const double exportMagnitude =
				column.valueFormat.exportScale.prefix == msr::ScalePrefix::None ? relativeMs / 1000.0 : relativeMs;
			msr::AppendExportMagnitude(oss, exportMagnitude, column.valueFormat);
			return;
		}
		oss << kMissingSampleCell_;
		return;
	}
	AppendStreamPayloadCsvCell(oss, *value, column.valueFormat);
}
} // namespace

namespace {
/// Columns and rows that FormatFrameCsv writes. Columns are empty when no CSV is written.
struct FrameCsvPlan_
{
	std::vector<PlannedColumn_> columns;
	std::vector<const agg::FrameRecord*> rows;
};

[[nodiscard]] FrameCsvPlan_ PlanFrameCsv_(const CaptureSegmentFramePackage& framePackage)
{
	FrameCsvPlan_ plan{};
	if (!framePackage.errorMessage.empty()) {
		return plan;
	}
	if (framePackage.frameExportCatalog.empty()) {
		return plan;
	}

	BuildPlannedColumns_(framePackage, plan.columns);
	if (plan.columns.empty()) {
		return plan;
	}

	// Resolve before prune: by default, a first present has no interval and its whole row is dropped.
	const std::optional<msr::StreamId> betweenPresentsStreamId = PresentedFrameTimeStreamId_(plan.columns);
	plan.rows.reserve(framePackage.frameRecords.size());
	for (const agg::FrameRecord& frame : framePackage.frameRecords) {
		if (!framePackage.keepFirstFrame && betweenPresentsStreamId &&
			!FrameHasStreamSample_(frame, *betweenPresentsStreamId)) {
			continue;
		}
		plan.rows.push_back(&frame);
	}

	PruneUnsampledColumns_(plan.columns, plan.rows, framePackage.allFrameCsvColumns);
	if (plan.columns.empty()) {
		plan.rows.clear();
	}
	return plan;
}
} // namespace

std::size_t CountFrameCsvRows(const CaptureSegmentFramePackage& framePackage)
{
	return PlanFrameCsv_(framePackage).rows.size();
}

std::string FormatFrameCsv(const CaptureSegmentFramePackage& framePackage)
{
	const FrameCsvPlan_ plan = PlanFrameCsv_(framePackage);
	if (plan.columns.empty()) {
		return {};
	}
	const std::vector<PlannedColumn_>& columns = plan.columns;
	const std::vector<const agg::FrameRecord*>& retainedFrames = plan.rows;

	std::ostringstream oss;
	for (std::size_t i = 0; i < columns.size(); ++i) {
		if (i > 0) {
			oss << ',';
		}
		oss << columns[i].header;
	}
	oss << '\n';
	oss << std::fixed << std::setprecision(3);

	const double sessionStartMs = static_cast<double>(framePackage.sessionStartNs) / 1e6;
	for (const agg::FrameRecord* frame : retainedFrames) {
		for (std::size_t col = 0; col < columns.size(); ++col) {
			if (col > 0) {
				oss << ',';
			}
			AppendCatalogCell_(oss, *frame, columns[col], sessionStartMs);
		}
		oss << '\n';
	}
	return oss.str();
}

void WriteFrameCsv(const CaptureSegmentFramePackage& framePackage, const FrameCsvOptions& options, std::ostream* out)
{
	const auto text = FormatFrameCsv(framePackage);
	if (text.empty()) {
		if (!framePackage.errorMessage.empty()) {
			spdlog::debug("skipping frames CSV: {}", framePackage.errorMessage);
		}
		return;
	}
	if (options.outputPath) {
		spdlog::info("writing frames CSV ({} rows) to '{}'", CountFrameCsvRows(framePackage),
					 PathForLogMessage(*options.outputPath));
		std::ofstream file(*options.outputPath);
		file << text;
	}
	if (out != nullptr) {
		*out << text;
	}
}
} // namespace pmon::lin::rpt
