// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <OverlayProto.h>

#include <Ui/SeriesBuffer.h>
#include <Ui/UiStore.h>

#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace pmon::lin::ovl {
/// One series' observable state with its identity (inspection).
struct SeriesStatsEntry
{
	/// Wire id of the series.
	uint16_t seriesId = 0;
	/// Token widgets bind to.
	std::string token{};
	/// Role from the schema.
	ui::SeriesUse use = ui::SeriesUse::Readout;
	/// Buffer state.
	ui::SeriesBufferStats stats{};
};

/// Counters of a SeriesStore.
struct SeriesStoreCounters
{
	/// Schema records applied.
	uint64_t schemas = 0;
	/// SeriesPoints records applied.
	uint64_t pointRecords = 0;
	/// Points stored.
	uint64_t pointsApplied = 0;
	/// Points whose series id is not in the schema (dropped).
	uint64_t unknownPoints = 0;
	/// SeriesClear records applied.
	uint64_t clears = 0;
};

/** injected framework-side replica of the recorder's series: the schema (token, kind, role, period) and one ui::SeriesBuffer per
 * series id. Record handlers on the I/O thread write while the render thread snapshots; the id map is guarded by
 * one lock and every buffer has its own. */
class SeriesStore
{
public:
	/// Creates an empty store with the default graph window.
	SeriesStore() = default;
	SeriesStore(const SeriesStore&) = delete;
	SeriesStore& operator=(const SeriesStore&) = delete;

	/// Replaces the series set with `schema` (a series whose declaration is unchanged keeps its points).
	void ApplySchema(const SeriesSchema& schema);
	/// Appends `points`; points for unknown series ids are counted and dropped.
	void ApplyPoints(const SeriesPoints& points);
	/// Clears one series or all of them.
	void ApplyClear(const SeriesClear& clear);
	/// Forgets the schema and every point (a forked child starts from nothing).
	void Reset();
	/// Applies the graph window (milliseconds) to every graph series, now and for later schemas.
	void SetWindowMs(uint32_t windowMs);
	/// Snapshots of every series, found by token.
	[[nodiscard]] ui::SeriesFrame Frame() const;
	/// Per-series state in series id order.
	[[nodiscard]] std::vector<SeriesStatsEntry> Stats() const;
	/// Counter snapshot.
	[[nodiscard]] SeriesStoreCounters Counters() const;
private:
	/// One declared series and its buffer.
	struct Entry_
	{
		/// Declaration as received.
		SeriesDescriptor descriptor{};
		/// Retained points.
		std::unique_ptr<ui::SeriesBuffer> buffer;
	};

	/// Guards `series_`, `windowMs_`, and `counters_`.
	mutable std::mutex mutex_;
	/// Series by wire id.
	std::map<uint16_t, Entry_> series_;
	/// Current graph window.
	uint32_t windowMs_ = ui::kGraphWindowMs;
	/// Counters.
	SeriesStoreCounters counters_{};
};
} // namespace pmon::lin::ovl
