// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <SeriesStore.h>

#include <utility>

namespace pmon::lin::ovl {
namespace {
/// Ui kind of a wire kind (Missing and unknown values read as Double).
ui::SeriesKind KindOf_(const uint8_t kind)
{
	switch ((SeriesTag)kind) {
	case SeriesTag::Int64:
		return ui::SeriesKind::Int64;
	case SeriesTag::UInt64:
		return ui::SeriesKind::UInt64;
	case SeriesTag::Bool:
		return ui::SeriesKind::Bool;
	case SeriesTag::Enum:
		return ui::SeriesKind::Enum;
	case SeriesTag::Missing:
	case SeriesTag::Double:
		break;
	}
	return ui::SeriesKind::Double;
}

/// Buffer properties for `descriptor`.
ui::SeriesSpec SpecOf_(const SeriesDescriptor& descriptor)
{
	return ui::SeriesSpec{
		.token = descriptor.token.Str(),
		.use = descriptor.role == (uint8_t)SeriesRole::Graph ? ui::SeriesUse::Graph : ui::SeriesUse::Readout,
		.kind = KindOf_(descriptor.kind),
		.periodNs = descriptor.periodNs,
		.enumId = descriptor.enumId,
	};
}

/// True when two declarations describe the same series.
bool SameDescriptor_(const SeriesDescriptor& a, const SeriesDescriptor& b)
{
	return a.seriesId == b.seriesId && a.token == b.token && a.kind == b.kind && a.role == b.role &&
		   a.periodNs == b.periodNs && a.enumId == b.enumId;
}
} // namespace

void SeriesStore::ApplySchema(const SeriesSchema& schema)
{
	const std::lock_guard lock(mutex_);
	std::map<uint16_t, Entry_> next;
	for (const SeriesDescriptor& descriptor : schema.series.Items()) {
		if (next.contains(descriptor.seriesId)) {
			continue;
		}
		const auto existing = series_.find(descriptor.seriesId);
		if (existing != series_.end() && SameDescriptor_(existing->second.descriptor, descriptor)) {
			next.emplace(descriptor.seriesId, std::move(existing->second));
			continue;
		}
		next.emplace(descriptor.seriesId,
					 Entry_{.descriptor = descriptor,
							.buffer = std::make_unique<ui::SeriesBuffer>(SpecOf_(descriptor), windowMs_)});
	}
	series_ = std::move(next);
	++counters_.schemas;
}

void SeriesStore::ApplyPoints(const SeriesPoints& points)
{
	const std::lock_guard lock(mutex_);
	++counters_.pointRecords;
	for (const SeriesPoint& point : points.points.Items()) {
		const auto found = series_.find(point.seriesId);
		if (found == series_.end()) {
			++counters_.unknownPoints;
			continue;
		}
		ui::SeriesBuffer& buffer = *found->second.buffer;
		if (point.tag == (uint8_t)SeriesTag::Missing) {
			buffer.PushMissing(point.timestampNs);
		} else {
			buffer.Push(point.timestampNs, KindOf_(point.tag), point.payload);
		}
		++counters_.pointsApplied;
	}
}

void SeriesStore::ApplyClear(const SeriesClear& clear)
{
	const std::lock_guard lock(mutex_);
	++counters_.clears;
	if (clear.seriesId == kSeriesClearAll) {
		for (auto& entry : series_) {
			entry.second.buffer->Clear();
		}
		return;
	}
	if (const auto found = series_.find(clear.seriesId); found != series_.end()) {
		found->second.buffer->Clear();
	}
}

void SeriesStore::Reset()
{
	const std::lock_guard lock(mutex_);
	series_.clear();
}

void SeriesStore::SetWindowMs(const uint32_t windowMs)
{
	const std::lock_guard lock(mutex_);
	windowMs_ = windowMs;
	for (auto& entry : series_) {
		entry.second.buffer->SetWindowMs(windowMs);
	}
}

ui::SeriesFrame SeriesStore::Frame() const
{
	const std::lock_guard lock(mutex_);
	ui::SeriesFrame frame;
	for (const auto& entry : series_) {
		frame.Add(entry.second.buffer->Snapshot());
	}
	return frame;
}

std::vector<SeriesStatsEntry> SeriesStore::Stats() const
{
	const std::lock_guard lock(mutex_);
	std::vector<SeriesStatsEntry> stats;
	stats.reserve(series_.size());
	for (const auto& entry : series_) {
		stats.push_back(SeriesStatsEntry{.seriesId = entry.first,
										 .token = entry.second.descriptor.token.Str(),
										 .use = entry.second.buffer->Spec().use,
										 .stats = entry.second.buffer->Stats()});
	}
	return stats;
}

SeriesStoreCounters SeriesStore::Counters() const
{
	const std::lock_guard lock(mutex_);
	return counters_;
}
} // namespace pmon::lin::ovl
