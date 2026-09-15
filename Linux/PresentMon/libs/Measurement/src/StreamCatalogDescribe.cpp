// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Measurement/StreamCatalogDescribe.h>

#include <algorithm>
#include <format>
#include <iomanip>
#include <ostream>
#include <string>
#include <vector>

namespace pmon::lin::msr {
namespace {
[[nodiscard]] bool BindingNeedsWorkloadCatalogContext_(const StreamBindingRequirement binding)
{
	return binding == StreamBindingRequirement::WorkloadPid || binding == StreamBindingRequirement::Both;
}
} // namespace

StreamResolutionScope ResolutionScopeForCatalogRow(const StreamBindingRequirement binding)
{
	switch (binding) {
	case StreamBindingRequirement::None:
		return StreamResolutionScope::Host;
	case StreamBindingRequirement::LogicalDeviceId:
		return StreamResolutionScope::Device;
	case StreamBindingRequirement::WorkloadPid:
	case StreamBindingRequirement::Both:
		return StreamResolutionScope::Workload;
	}
	return StreamResolutionScope::Host;
}

StreamCatalogAvailability ListCatalogAvailability(const StreamBindingRequirement binding,
												  const bool providerMarkedAvailable, const bool hasStreamId,
												  const bool workloadCatalogLocked)
{
	if (hasStreamId) {
		return StreamCatalogAvailability::Available;
	}
	if (BindingNeedsWorkloadCatalogContext_(binding) && !workloadCatalogLocked) {
		return StreamCatalogAvailability::Pending;
	}
	(void)providerMarkedAvailable;
	return StreamCatalogAvailability::Unavailable;
}

std::string_view DescribeStreamResolutionScope(const StreamResolutionScope scope)
{
	switch (scope) {
	case StreamResolutionScope::Host:
		return "host";
	case StreamResolutionScope::Device:
		return "device";
	case StreamResolutionScope::Workload:
		return "workload";
	}
	return "host";
}

std::string_view DescribeStreamCatalogAvailability(const StreamCatalogAvailability availability)
{
	switch (availability) {
	case StreamCatalogAvailability::Pending:
		return "pending";
	case StreamCatalogAvailability::Available:
		return "available";
	case StreamCatalogAvailability::Unavailable:
		return "unavailable";
	}
	return "unavailable";
}

namespace {
[[nodiscard]] const char* VisibilityLabel_(const StreamVisibility visibility)
{
	return visibility == StreamVisibility::Public ? "public" : "private";
}

[[nodiscard]] const char* DeliveryLabel_(const StreamDelivery delivery)
{
	switch (delivery) {
	case StreamDelivery::Event:
		return "event";
	case StreamDelivery::Static:
		return "static";
	}
	return "unknown";
}

[[nodiscard]] std::string PollOptionalMsForList_(const StreamPollSchedule& schedule,
												 const std::optional<std::uint64_t>& periodNs)
{
	if (!StreamUsesSubscriptionPoll(schedule)) {
		return "-";
	}
	if (periodNs) {
		return std::format("{:.1f}", static_cast<double>(*periodNs) / 1'000'000.0);
	}
	return "-";
}

[[nodiscard]] bool IncludeCatalogLeafInList_(const CatalogStreamEntry& leaf, const bool showPrivate)
{
	return showPrivate || leaf.visibility == StreamVisibility::Public;
}

[[nodiscard]] std::vector<std::string> CatalogRowCells_(const CatalogStreamEntry& leaf, const std::string_view scope,
														const bool includeVisibilityColumn)
{
	const StreamValueFormat& valueFormat = leaf.valueFormat;
	const StreamPollSchedule& pollSchedule = leaf.pollSchedule;
	std::vector<std::string> cells{leaf.catalogId, leaf.csvColumnName, std::to_string(leaf.exportOrdinal)};
	if (includeVisibilityColumn) {
		cells.push_back(VisibilityLabel_(leaf.visibility));
	}
	cells.insert(
		cells.end(),
		{DeliveryLabel_(leaf.delivery),
		 std::string{DescribeStreamResolutionScope(ResolutionScopeForCatalogRow(leaf.streamBinding))},
		 std::string{DescribeStreamCatalogAvailability(leaf.availability)},
		 std::string{DescribeValueKind(valueFormat.kind)}, std::to_string(static_cast<unsigned>(valueFormat.places)),
		 std::string{DescribePhysicalUnit(valueFormat.unit)},
		 std::string{DescribeScalePrefix(valueFormat.exportScale.prefix)},
		 std::string{DescribeScalePrefix(valueFormat.displayScale.prefix)},
		 valueFormat.sessionRelativeTime ? "yes" : "no", std::string{DescribeStreamPollMode(pollSchedule.mode)},
		 PollOptionalMsForList_(pollSchedule, pollSchedule.defaultPeriodNs),
		 PollOptionalMsForList_(pollSchedule, pollSchedule.minPeriodNs),
		 PollOptionalMsForList_(pollSchedule, pollSchedule.maxPeriodNs), std::string{scope}});
	return cells;
}

[[nodiscard]] std::vector<std::string> CatalogHeaderCells_(const bool includeVisibilityColumn)
{
	std::vector<std::string> header{"catalog_id", "csv_column", "export_ordinal"};
	if (includeVisibilityColumn) {
		header.push_back("visibility");
	}
	header.insert(header.end(), {"delivery", "resolution_scope", "status", "value_kind", "places", "unit",
								 "export_scale", "display_scale", "session_relative_time", "poll_mode",
								 "poll_default_ms", "poll_min_ms", "poll_max_ms", "scope"});
	return header;
}

void AppendCsvField_(std::ostream& out, const std::string& value)
{
	if (value.find_first_of(",\"\n\r") == std::string::npos) {
		out << value;
		return;
	}
	out << '"';
	for (const char ch : value) {
		if (ch == '"') {
			out << "\"\"";
		} else {
			out << ch;
		}
	}
	out << '"';
}

void AppendCsvRow_(std::ostream& out, const std::vector<std::string>& row)
{
	for (std::size_t column = 0; column < row.size(); ++column) {
		if (column > 0) {
			out << ',';
		}
		AppendCsvField_(out, row[column]);
	}
	out << '\n';
}

[[nodiscard]] int ExportOrdinalFromListRow_(const std::vector<std::string>& row) { return std::stoi(row[2]); }

[[nodiscard]] std::vector<std::vector<std::string>> BuildStreamCatalogTableRows_(
	const StreamCatalog& catalog, const StreamCatalogListOptions& options)
{
	const bool includeVisibilityColumn = options.showPrivate;
	std::vector<std::vector<std::string>> dataRows;
	for (const CatalogStreamEntry& leaf : catalog.global) {
		if (!IncludeCatalogLeafInList_(leaf, options.showPrivate)) {
			continue;
		}
		dataRows.push_back(CatalogRowCells_(leaf, "global", includeVisibilityColumn));
	}
	for (const DeviceStreamCatalog& section : catalog.devices) {
		for (const CatalogStreamEntry& leaf : section.streams) {
			if (!IncludeCatalogLeafInList_(leaf, options.showPrivate)) {
				continue;
			}
			dataRows.push_back(
				CatalogRowCells_(leaf, std::format("gpu={}", section.device.id.value), includeVisibilityColumn));
		}
	}
	std::ranges::sort(dataRows, [](const std::vector<std::string>& a, const std::vector<std::string>& b) {
		const int ordA = ExportOrdinalFromListRow_(a);
		const int ordB = ExportOrdinalFromListRow_(b);
		if (ordA != ordB) {
			return ordA < ordB;
		}
		return a.front() < b.front();
	});
	std::vector<std::vector<std::string>> rows;
	rows.push_back(CatalogHeaderCells_(includeVisibilityColumn));
	rows.insert(rows.end(), dataRows.begin(), dataRows.end());
	return rows;
}

void PrintAlignedTable_(std::ostream& out, const std::vector<std::vector<std::string>>& rows)
{
	if (rows.empty()) {
		return;
	}
	const std::size_t columnCount = rows.front().size();
	std::vector<std::size_t> widths(columnCount, 0);
	for (const std::vector<std::string>& row : rows) {
		for (std::size_t column = 0; column < columnCount && column < row.size(); ++column) {
			widths[column] = std::max(widths[column], row[column].size());
		}
	}
	const std::size_t gap = 2;
	for (const std::vector<std::string>& row : rows) {
		for (std::size_t column = 0; column < columnCount; ++column) {
			const std::string& cell = column < row.size() ? row[column] : std::string{};
			out << std::left << std::setw(static_cast<int>(widths[column])) << cell;
			if (column + 1 < columnCount) {
				out << std::string(gap, ' ');
			}
		}
		out << '\n';
	}
}
} // namespace

std::string_view DescribeValueKind(const ValueKind kind)
{
	switch (kind) {
	case ValueKind::Float:
		return "float";
	case ValueKind::Integer:
		return "integer";
	case ValueKind::Hex:
		return "hex";
	case ValueKind::Scientific:
		return "scientific";
	case ValueKind::String:
		return "string";
	}
	return "unknown";
}

std::string_view DescribePhysicalUnit(const PhysicalUnit unit)
{
	switch (unit) {
	case PhysicalUnit::None:
		return "none";
	case PhysicalUnit::Second:
		return "second";
	case PhysicalUnit::Hertz:
		return "hertz";
	case PhysicalUnit::Frame:
		return "frame";
	case PhysicalUnit::Byte:
		return "byte";
	case PhysicalUnit::Bit:
		return "bit";
	case PhysicalUnit::Pixel:
		return "pixel";
	case PhysicalUnit::Texel:
		return "texel";
	case PhysicalUnit::Vertex:
		return "vertex";
	case PhysicalUnit::Triangle:
		return "triangle";
	case PhysicalUnit::DrawCall:
		return "draw_call";
	case PhysicalUnit::ShaderInvocation:
		return "shader_invocation";
	case PhysicalUnit::Watt:
		return "watt";
	case PhysicalUnit::Joule:
		return "joule";
	case PhysicalUnit::Volt:
		return "volt";
	case PhysicalUnit::Ampere:
		return "ampere";
	case PhysicalUnit::DegreeCelsius:
		return "degree_celsius";
	case PhysicalUnit::Kelvin:
		return "kelvin";
	case PhysicalUnit::Fahrenheit:
		return "fahrenheit";
	case PhysicalUnit::Pascal:
		return "pascal";
	case PhysicalUnit::Bar:
		return "bar";
	case PhysicalUnit::Meter:
		return "meter";
	case PhysicalUnit::MeterPerSecond:
		return "meter_per_second";
	case PhysicalUnit::Radian:
		return "radian";
	case PhysicalUnit::Degree:
		return "degree";
	case PhysicalUnit::Percent:
		return "percent";
	case PhysicalUnit::Ratio:
		return "ratio";
	case PhysicalUnit::Count:
		return "count";
	case PhysicalUnit::OpaqueIdentifier:
		return "opaque_id";
	case PhysicalUnit::Dimensionless:
		return "dimensionless";
	}
	return "unknown";
}

std::string_view DescribeScalePrefix(const ScalePrefix prefix)
{
	switch (prefix) {
	case ScalePrefix::Femto:
		return "femto";
	case ScalePrefix::Pico:
		return "pico";
	case ScalePrefix::Nano:
		return "nano";
	case ScalePrefix::Micro:
		return "micro";
	case ScalePrefix::Milli:
		return "milli";
	case ScalePrefix::Centi:
		return "centi";
	case ScalePrefix::Deci:
		return "deci";
	case ScalePrefix::None:
		return "none";
	case ScalePrefix::Deca:
		return "deca";
	case ScalePrefix::Hecto:
		return "hecto";
	case ScalePrefix::Kilo:
		return "kilo";
	case ScalePrefix::Mega:
		return "mega";
	case ScalePrefix::Giga:
		return "giga";
	case ScalePrefix::Tera:
		return "tera";
	case ScalePrefix::Peta:
		return "peta";
	case ScalePrefix::Kibi:
		return "kibi";
	case ScalePrefix::Mebi:
		return "mebi";
	case ScalePrefix::Gibi:
		return "gibi";
	case ScalePrefix::Tebi:
		return "tebi";
	case ScalePrefix::Pebi:
		return "pebi";
	}
	return "unknown";
}

std::string_view DescribeStreamPollMode(const StreamPollMode mode)
{
	switch (mode) {
	case StreamPollMode::Polled:
		return "polled";
	case StreamPollMode::EventDriven:
		return "event_driven";
	case StreamPollMode::Static:
		return "static";
	}
	return "unknown";
}

void AppendStreamCatalogFormatColumns(std::ostream& out, const StreamValueFormat& valueFormat,
									  const StreamPollSchedule& pollSchedule)
{
	out << DescribeValueKind(valueFormat.kind) << '\t' << static_cast<unsigned>(valueFormat.places) << '\t'
		<< DescribePhysicalUnit(valueFormat.unit) << '\t' << DescribeScalePrefix(valueFormat.exportScale.prefix) << '\t'
		<< DescribeScalePrefix(valueFormat.displayScale.prefix) << '\t'
		<< (valueFormat.sessionRelativeTime ? "yes" : "no") << '\t' << DescribeStreamPollMode(pollSchedule.mode) << '\t'
		<< PollOptionalMsForList_(pollSchedule, pollSchedule.defaultPeriodNs) << '\t'
		<< PollOptionalMsForList_(pollSchedule, pollSchedule.minPeriodNs) << '\t'
		<< PollOptionalMsForList_(pollSchedule, pollSchedule.maxPeriodNs);
}

void PrintStreamCatalog(std::ostream& out, const StreamCatalog& catalog, const StreamCatalogListOptions& options)
{
	PrintAlignedTable_(out, BuildStreamCatalogTableRows_(catalog, options));
}

void PrintStreamCatalogCsv(std::ostream& out, const StreamCatalog& catalog, const StreamCatalogListOptions& options)
{
	for (const std::vector<std::string>& row : BuildStreamCatalogTableRows_(catalog, options)) {
		AppendCsvRow_(out, row);
	}
}
} // namespace pmon::lin::msr
