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
#include <vector>

namespace pmon::lin::rpt {
namespace msr = pmon::lin::msr;

namespace {
struct PlannedColumn_
{
	int exportOrdinal = 0;
	std::string header;
	std::optional<msr::StreamId> streamId;
	msr::StreamValueFormat valueFormat{};
};

void BuildPlannedColumns_(const CaptureSegmentFramePackage& framePackage, std::vector<PlannedColumn_>& out)
{
	out.clear();
	for (const msr::CatalogStreamEntry& leaf : framePackage.frameExportCatalog) {
		PlannedColumn_ column{leaf.exportOrdinal, leaf.csvColumnName, std::nullopt, leaf.valueFormat};
		if (leaf.streamId) {
			column.streamId = *leaf.streamId;
		}
		out.push_back(std::move(column));
	}
	std::ranges::sort(
		out, [](const PlannedColumn_& a, const PlannedColumn_& b) { return a.exportOrdinal < b.exportOrdinal; });
}

void AppendCatalogCell_(std::ostringstream& oss, const agg::FrameRecord& frame, const PlannedColumn_& column,
						const double sessionStartMs)
{
	if (!column.streamId) {
		return;
	}
	const std::optional<msr::StreamPayload> value = LookupFrameValue(frame, *column.streamId);
	if (!value) {
		return;
	}
	if (column.valueFormat.sessionRelativeTime) {
		if (const std::optional<double> scalar = msr::StreamPayloadAsDouble(*value)) {
			const double relativeMs = *scalar >= sessionStartMs ? *scalar - sessionStartMs : 0.0;
			msr::AppendExportMagnitude(oss, relativeMs, column.valueFormat);
			return;
		}
	}
	AppendStreamPayloadCsvCell(oss, *value, column.valueFormat);
}
} // namespace

std::string FormatFrameCsv(const CaptureSegmentFramePackage& framePackage)
{
	if (!framePackage.errorMessage.empty()) {
		return {};
	}
	if (framePackage.frameExportCatalog.empty()) {
		return {};
	}

	std::vector<PlannedColumn_> columns;
	BuildPlannedColumns_(framePackage, columns);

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
	for (const agg::FrameRecord& frame : framePackage.frameRecords) {
		for (std::size_t col = 0; col < columns.size(); ++col) {
			if (col > 0) {
				oss << ',';
			}
			AppendCatalogCell_(oss, frame, columns[col], sessionStartMs);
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
		spdlog::info("writing frames CSV ({} rows) to '{}'", framePackage.frameRecords.size(),
					 PathForLogMessage(*options.outputPath));
		std::ofstream file(*options.outputPath);
		file << text;
	}
	if (out != nullptr) {
		*out << text;
	}
}
} // namespace pmon::lin::rpt
