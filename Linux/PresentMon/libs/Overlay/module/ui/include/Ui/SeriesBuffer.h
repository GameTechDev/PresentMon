// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace pmon::lin::ui {
/// Value kind of a series (mirrors the recorder's scalar kinds; Ui does not depend on the wire layer).
enum class SeriesKind : uint8_t
{
	Double,
	Int64,
	UInt64,
	Bool,
	Enum,
};

/// How a series is retained and shown.
enum class SeriesUse : uint8_t
{
	/// Only the newest point is kept.
	Readout,
	/// A time window of points is kept for plotting.
	Graph,
};

/// Event-driven series assumed rate ceiling in Hz (sizes graph capacity).
inline constexpr uint32_t kEventRateCeilingHz = 1000;

/// Fixed properties of one series buffer.
struct SeriesSpec
{
	/// Stable name widgets bind to.
	std::string token{};
	/// Retention policy.
	SeriesUse use = SeriesUse::Readout;
	/// Value kind of the points.
	SeriesKind kind = SeriesKind::Double;
	/// Sampling period in nanoseconds for polled series; 0 for event-driven series.
	uint64_t periodNs = 0;
	/// Enum set id when `kind` is Enum.
	uint32_t enumId = 0;
	/// Assumed event rate ceiling in Hz for event-driven graphs.
	uint32_t eventRateHz = kEventRateCeilingHz;

	/// Field-wise equality.
	bool operator==(const SeriesSpec&) const = default;
};

/// One typed point. `bits` holds a double bit pattern, a signed or unsigned integer, 0/1, or an enum key.
struct SeriesPointValue
{
	/// Sample time (monotonic nanoseconds).
	int64_t timestampNs = 0;
	/// Value bits (meaningless when `missing`).
	uint64_t bits = 0;
	/// Kind of `bits`.
	SeriesKind kind = SeriesKind::Double;
	/// True when the source had no value at this time.
	bool missing = false;
};

/// Converts a point's value to a double for display and plotting (0 for missing points).
[[nodiscard]] double SeriesPointAsDouble(const SeriesPointValue& point);
/// Observable state of one series buffer (inspection).
struct SeriesBufferStats
{
	/// Maximum retained points.
	uint32_t capacity = 0;
	/// Retained points (missing included).
	uint32_t size = 0;
	/// Pushes so far (points plus missing marks and clears); changes whenever the buffer changes.
	uint64_t generation = 0;
	/// Points discarded by capacity or window pruning.
	uint64_t dropped = 0;
	/// Pushes that carried no value.
	uint64_t missing = 0;
	/// Oldest retained point time; 0 when empty.
	int64_t firstNs = 0;
	/// Newest retained point time; 0 when empty.
	int64_t lastNs = 0;
	/// Newest value; empty when empty or the newest point is missing.
	std::optional<double> newest = std::nullopt;
	/// Smallest retained value; empty when no retained point has a value.
	std::optional<double> min = std::nullopt;
	/// Largest retained value; empty when no retained point has a value.
	std::optional<double> max = std::nullopt;
};

/// Copy of one series for rendering.
struct SeriesSnapshot
{
	/// Properties of the series.
	SeriesSpec spec{};
	/// Retained points, oldest first.
	std::vector<SeriesPointValue> points{};
	/// Window length in milliseconds applied to the series.
	uint32_t windowMs = 0;
	/// Observable state at copy time.
	SeriesBufferStats stats{};

	/// Newest value; empty when no points or the newest is missing.
	[[nodiscard]] std::optional<double> Newest() const { return stats.newest; }
};

/// Snapshots of every bound series for one rendered frame, found by token.
class SeriesFrame
{
public:
	/// Adds `snapshot` (replacing any series with the same token).
	void Add(SeriesSnapshot snapshot);
	/// Snapshot of `token`; null when the series is unknown.
	[[nodiscard]] const SeriesSnapshot* Find(const std::string& token) const;
	/// All snapshots in insertion order.
	[[nodiscard]] const std::vector<SeriesSnapshot>& All() const { return series_; }
private:
	/// Snapshots in insertion order.
	std::vector<SeriesSnapshot> series_;
	/// Token -> index in `series_`.
	std::unordered_map<std::string, std::size_t> index_;
};

/** Bounded retention of one series' typed points. Readouts keep one point; graphs keep a time window (older than
 * newest - window pruned) and a capacity derived from the period or event rate ceiling. Thread-safe: every method
 * takes the buffer's own lock. */
class SeriesBuffer
{
public:
	/// Default graph window in milliseconds.
	static constexpr uint32_t kDefaultWindowMs = 5000;

	/// Creates an empty buffer for `spec` retaining `windowMs` of history when it is a graph.
	explicit SeriesBuffer(SeriesSpec spec, uint32_t windowMs = kDefaultWindowMs);
	SeriesBuffer(const SeriesBuffer&) = delete;
	SeriesBuffer& operator=(const SeriesBuffer&) = delete;

	/// Capacity in points for `spec` at `windowMs` (1 for readouts).
	[[nodiscard]] static uint32_t CapacityFor(const SeriesSpec& spec, uint32_t windowMs);

	/// Appends a value point; a timestamp older than the newest point is accepted (callers deliver in order).
	void Push(int64_t timestampNs, SeriesKind kind, uint64_t bits);
	/// Appends a point with no value.
	void PushMissing(int64_t timestampNs);
	/// Drops every retained point (counters keep running; generation changes).
	void Clear();
	/// Changes the graph window and re-prunes.
	void SetWindowMs(uint32_t windowMs);
	/// Observable state.
	[[nodiscard]] SeriesBufferStats Stats() const;
	/// Copy of the spec, retained points, and stats under one lock.
	[[nodiscard]] SeriesSnapshot Snapshot() const;
	/// Fixed properties.
	[[nodiscard]] const SeriesSpec& Spec() const { return spec_; }
private:
	/// Appends `point`, then prunes by window and capacity; caller holds `mutex_`.
	void Append_(const SeriesPointValue& point);
	/// Drops points beyond the window or capacity; caller holds `mutex_`.
	void Prune_();
	/// Stats; caller holds `mutex_`.
	[[nodiscard]] SeriesBufferStats StatsLocked_() const;

	/// Fixed properties.
	const SeriesSpec spec_;
	/// Guards everything below.
	mutable std::mutex mutex_;
	/// Window in milliseconds.
	uint32_t windowMs_;
	/// Capacity in points.
	uint32_t capacity_;
	/// Retained points, oldest first.
	std::vector<SeriesPointValue> points_;
	/// See SeriesBufferStats.
	uint64_t generation_ = 0;
	/// See SeriesBufferStats.
	uint64_t dropped_ = 0;
	/// See SeriesBufferStats.
	uint64_t missing_ = 0;
};
} // namespace pmon::lin::ui
