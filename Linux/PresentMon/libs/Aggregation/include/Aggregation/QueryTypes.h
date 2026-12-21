// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Measurement/StreamEvent.h>

#include <cstdint>
#include <optional>
#include <variant>
#include <vector>

namespace pmon::lin::agg {
/// Opaque registration handle returned by {@link QueryEngine::Register}.
struct QueryHandle
{
	/// Non-zero when valid.
	std::uint64_t value = 0;

	[[nodiscard]] friend bool operator==(QueryHandle, QueryHandle) = default;
};

/// How samples contribute to Mean, Percentile, and Mode.
enum class StatWeighting : std::uint8_t
{
	/// Each sample counts once (default).
	PerSample,
	/// Each sample is held until the next; the window's left edge uses the last sample before it.
	TimeHeld,
};

/// Mean of the samples in the window.
struct MeanStat
{
	/// How samples contribute to the mean.
	StatWeighting weighting = StatWeighting::PerSample;
};

/// Percentile of the samples in the window, interpolated between ranks.
struct PercentileStat
{
	/// Fraction in [0, 1].
	double fraction = 0.5;
	/// How samples contribute to the percentile.
	StatWeighting weighting = StatWeighting::PerSample;
};

/// Exponential moving average kept as one running value per series and offset, starting at the first sample folded.
/// Samples fold on arrival once they are at or before `newest - offsetNs`; out-of-order samples older than the
/// newest folded one are discarded. A poll returns the held value and does not decay it; the poll time and the
/// window length do not apply.
struct EmaStat
{
	/// Time constant in nanoseconds; must be positive.
	double tauNs = 0.0;
};

/// `scale * count / sum` over the window, i.e. scale divided by the mean.
struct ReciprocalMeanStat
{
	/// Numerator scale.
	double scale = 1.0;
};

/// Smallest sample in the window.
struct MinStat
{
};

/// Largest sample in the window.
struct MaxStat
{
};

/// Most recent sample in the window.
struct NewestStat
{
};

/// Earliest sample in the window.
struct OldestStat
{
};

/// Number of samples in the window.
struct CountStat
{
};

/// Most frequent value in the window.
struct ModeStat
{
	/// How samples contribute to the mode.
	StatWeighting weighting = StatWeighting::PerSample;
};

/// True when any sample in the window is true.
struct AnyStat
{
};

/// True when every sample in the window is true.
struct AllStat
{
};

/// Statistic requested for one query element; the alternative selects the statistic and holds its parameters.
using StatSpec = std::variant<MeanStat, PercentileStat, EmaStat, ReciprocalMeanStat, MinStat, MaxStat, NewestStat,
							  OldestStat, CountStat, ModeStat, AnyStat, AllStat>;

/// Half-open window `[now - offsetNs - lengthNs, now - offsetNs)`.
struct WindowSpec
{
	/// Offset F from `now` to the window's right edge (nanoseconds).
	std::int64_t offsetNs = 0;
	/// Window length L (nanoseconds).
	std::int64_t lengthNs = 0;
};

/// One registered poll element.
struct QueryElement
{
	/// Stream to read.
	msr::StreamId streamId{};
	/// Statistic and its parameters.
	StatSpec stat{};
	/// Optional per-element window; empty uses the set's default. EMA elements use only `offsetNs`.
	std::optional<WindowSpec> window;
};

/// Enum key stored as a signed 32-bit value on the wire and in query results.
using EnumKey = std::int32_t;

/// Typed scalar result of one query item.
using QueryValue = std::variant<std::monostate, double, std::int64_t, std::uint64_t, bool, EnumKey>;

/// Why a query item has no usable value, or Ok when it does.
enum class ItemStatus : std::uint8_t
{
	Ok,
	NoData,
	Partial,
	Unavailable,
};

/// One element of a poll result, in registration order.
struct QueryItem
{
	/// Availability of `value`.
	ItemStatus status = ItemStatus::NoData;
	/// Typed scalar when `status` is Ok; otherwise monostate.
	QueryValue value = std::monostate{};
};

/// Result of one {@link QueryEngine::Poll}.
struct QueryResult
{
	/// Monotonic poll sequence for this handle.
	std::uint64_t sequence = 0;
	/// `nowNs` passed to Poll.
	std::int64_t pollTimeNs = 0;
	/// Active swap chain selected for this poll (0 when none).
	std::uint64_t selectedSwapchain = 0;
	/// Items in registration order.
	std::vector<QueryItem> items;
};
} // namespace pmon::lin::agg
