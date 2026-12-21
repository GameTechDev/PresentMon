// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Ipc/Wire.h>

#include <cstddef>
#include <cstdint>

namespace pmon::lin::ovl {
// Overlay channel records (range 0x05xx). Recorder-to-framework traffic uses the reactor's ordered queue; the injected
// framework I/O thread dispatches each record to a registered handler. Control keeps only the newest value in an inbox.

/// Targeting and panel state.
inline constexpr uint16_t kOverlayControl = 0x0501;

/// Recorder to injected framework: whether this process is the locked presenter (only the presenter draws) and the
/// panel visibility.
struct OverlayControl
{
	uint8_t isPresenter = 0;
	uint8_t visible = 1;

	template <class Archive>
	void serialize(Archive& archive)
	{
		archive(isPresenter, visible);
	}
};

/// Recorder to injected framework: describes the series the recorder will publish (SeriesSchema).
inline constexpr uint16_t kOverlaySeriesSchema = 0x0505;
/// Recorder to injected framework: timestamped points of one or more series (SeriesPoints).
inline constexpr uint16_t kOverlaySeriesPoints = 0x0506;
/// Recorder to injected framework: drops the retained points of one series or of all series (SeriesClear).
inline constexpr uint16_t kOverlaySeriesClear = 0x0507;
/// 0x0508 is reserved for SeriesPrefill (not implemented).
inline constexpr uint16_t kOverlaySeriesPrefillReserved = 0x0508;

/// Most series one schema describes.
inline constexpr std::size_t kMaxSeries = 32;
/// Most points one SeriesPoints record carries.
inline constexpr std::size_t kMaxPointsPerRecord = 64;
/// Longest series token.
inline constexpr std::size_t kSeriesTokenBytes = 32;
/// SeriesClear id that clears every series.
inline constexpr uint16_t kSeriesClearAll = 0xFFFF;

/// Value kind of a series point (Missing carries no payload).
enum class SeriesTag : uint8_t
{
	Missing = 0,
	Double = 1,
	Int64 = 2,
	UInt64 = 3,
	Bool = 4,
	Enum = 5,
};

/// How the panel uses a series.
enum class SeriesRole : uint8_t
{
	/// Only the newest value is shown.
	Readout = 0,
	/// A time window is retained and plotted.
	Graph = 1,
};

/// One series declaration in a SeriesSchema.
struct SeriesDescriptor
{
	/// Id points refer to (unique within a schema).
	uint16_t seriesId = 0;
	/// Stable name widgets bind to (`frame_time`, ...).
	ipc::BoundedString<kSeriesTokenBytes> token{};
	/// Value kind of the series (a SeriesTag other than Missing).
	uint8_t kind = (uint8_t)SeriesTag::Double;
	/// SeriesRole of the series.
	uint8_t role = (uint8_t)SeriesRole::Readout;
	/// Sampling period in nanoseconds for polled series; 0 for event-driven series.
	uint64_t periodNs = 0;
	/// Enum set id when `kind` is Enum; otherwise 0.
	uint32_t enumId = 0;

	template <class Archive>
	void serialize(Archive& archive)
	{
		archive(seriesId, token, kind, role, periodNs, enumId);
	}
};

/// Recorder to injected framework: the complete series set (replaces any previous schema).
struct SeriesSchema
{
	/// Declared series.
	ipc::BoundedArray<SeriesDescriptor, kMaxSeries> series{};

	template <class Archive>
	void serialize(Archive& archive)
	{
		archive(series);
	}
};

/// One timestamped value of a series; `payload` holds the bits selected by `tag`.
struct SeriesPoint
{
	/// Series the point belongs to.
	uint16_t seriesId = 0;
	/// Sample time in recorder monotonic nanoseconds.
	int64_t timestampNs = 0;
	/// SeriesTag of `payload`.
	uint8_t tag = (uint8_t)SeriesTag::Missing;
	/// Value bits (double bit pattern, signed/unsigned integer, 0/1, or enum key).
	uint64_t payload = 0;

	template <class Archive>
	void serialize(Archive& archive)
	{
		archive(seriesId, timestampNs, tag, payload);
	}
};

/// Recorder to injected framework: points of one raw event or one poll.
struct SeriesPoints
{
	/// Points in publication order.
	ipc::BoundedArray<SeriesPoint, kMaxPointsPerRecord> points{};

	template <class Archive>
	void serialize(Archive& archive)
	{
		archive(points);
	}
};

/// Recorder to injected framework: drops retained points of `seriesId` (kSeriesClearAll: every series).
struct SeriesClear
{
	/// Series to clear.
	uint16_t seriesId = kSeriesClearAll;

	template <class Archive>
	void serialize(Archive& archive)
	{
		archive(seriesId);
	}
};

/// Upper bound of any encoded series record body (count prefix plus worst-case elements).
inline constexpr std::size_t kSeriesSchemaMaxBytes =
	sizeof(uint16_t) + kMaxSeries * (2 + (2 + kSeriesTokenBytes) + 1 + 1 + 8 + 4);
inline constexpr std::size_t kSeriesPointsMaxBytes = sizeof(uint16_t) + kMaxPointsPerRecord * (2 + 8 + 1 + 8);
static_assert(kSeriesSchemaMaxBytes <= 4096, "SeriesSchema must fit one Overlay datagram");
static_assert(kSeriesPointsMaxBytes <= 4096, "SeriesPoints must fit one Overlay datagram");
} // namespace pmon::lin::ovl
