// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <cstdint>

namespace pmon::lin::msr {
/// Whether a stream contributes to per-frame rows or only segment-level sampling.
enum class StreamAggregationParticipation : std::uint8_t
{
	/// Polled or event telemetry latched to frame anchor time; also segment rollups when sampled.
	Segment,
	/// Grouped by {@link StreamEvent::groupId}; fills {@link agg::FrameRecord::frameFields}.
	Frame,
};

/// Whether a frame stream must arrive before the frame row is finalized (provider-defined completion set).
enum class FrameStreamEssentiality : std::uint8_t
{
	Essential,
	Optional,
};

/// Typed scalar kind of a stream's payload for query registration and wire encoding.
enum class ScalarKind : std::uint8_t
{
	/// Floating-point sample (payload as double).
	Double = 0,
	/// Signed 64-bit integer (payload as int32/int64 via StreamPayload).
	Int64 = 1,
	/// Unsigned 64-bit integer (payload as uint32/uint64).
	UInt64 = 2,
	/// Boolean carried as uint32 0/1.
	Bool = 3,
	/// Enum key carried as int32; `enumId` names the enum set.
	Enum = 4,
};

/// Provider-declared aggregation semantics (propagated with catalog; session may override later).
struct StreamAggregationBinding
{
	StreamAggregationParticipation participation = StreamAggregationParticipation::Segment;
	FrameStreamEssentiality frameEssentiality = FrameStreamEssentiality::Essential;
	/// When true (frame streams only), {@link agg::FrameRecord::frameAnchorTimeMs} uses this stream's scalar payload.
	bool frameTimeAnchor = false;
	/// When true, each event is also observed for segment {@link StreamStats} (e.g. per-frame duration samples).
	bool segmentSampleEachEvent = false;
	/// When true, TimeHeld weighting may be used: each sample is held until the next one.
	bool holdSemantics = false;
	/// Scalar kind of the stream's payload (default Double).
	ScalarKind valueKind = ScalarKind::Double;
	/// Enum set id when `valueKind` is Enum; otherwise 0.
	std::uint32_t enumId = 0;
};

namespace aggb {
inline constexpr StreamAggregationBinding kSegmentDefault{
	.participation = StreamAggregationParticipation::Segment,
	.frameEssentiality = FrameStreamEssentiality::Essential,
	.frameTimeAnchor = false,
	.segmentSampleEachEvent = true,
	.holdSemantics = false,
	.valueKind = ScalarKind::Double,
	.enumId = 0,
};

/// Polled gauge: segment samples with hold semantics for TimeHeld window stats.
inline constexpr StreamAggregationBinding kSegmentHold{
	.participation = StreamAggregationParticipation::Segment,
	.frameEssentiality = FrameStreamEssentiality::Essential,
	.frameTimeAnchor = false,
	.segmentSampleEachEvent = true,
	.holdSemantics = true,
	.valueKind = ScalarKind::Double,
	.enumId = 0,
};

inline constexpr StreamAggregationBinding kFrameEssential{
	.participation = StreamAggregationParticipation::Frame,
	.frameEssentiality = FrameStreamEssentiality::Essential,
	.frameTimeAnchor = false,
	.segmentSampleEachEvent = false,
	.holdSemantics = false,
	.valueKind = ScalarKind::Double,
	.enumId = 0,
};

/// Essential frame stream whose payload is a UInt64 handle (e.g. `#swapchain_handle`).
inline constexpr StreamAggregationBinding kFrameEssentialUInt64{
	.participation = StreamAggregationParticipation::Frame,
	.frameEssentiality = FrameStreamEssentiality::Essential,
	.frameTimeAnchor = false,
	.segmentSampleEachEvent = false,
	.holdSemantics = false,
	.valueKind = ScalarKind::UInt64,
	.enumId = 0,
};

inline constexpr StreamAggregationBinding kFrameEssentialAnchor{
	.participation = StreamAggregationParticipation::Frame,
	.frameEssentiality = FrameStreamEssentiality::Essential,
	.frameTimeAnchor = true,
	.segmentSampleEachEvent = false,
	.holdSemantics = false,
	.valueKind = ScalarKind::Double,
	.enumId = 0,
};

inline constexpr StreamAggregationBinding kFrameEssentialSegmentSample{
	.participation = StreamAggregationParticipation::Frame,
	.frameEssentiality = FrameStreamEssentiality::Essential,
	.frameTimeAnchor = false,
	.segmentSampleEachEvent = true,
	.holdSemantics = false,
	.valueKind = ScalarKind::Double,
	.enumId = 0,
};

/// Group-correlated frame field that may be absent while still contributing emitted values to segment statistics.
inline constexpr StreamAggregationBinding kFrameOptionalSegmentSample{
	.participation = StreamAggregationParticipation::Frame,
	.frameEssentiality = FrameStreamEssentiality::Optional,
	.frameTimeAnchor = false,
	.segmentSampleEachEvent = true,
	.holdSemantics = false,
	.valueKind = ScalarKind::Double,
	.enumId = 0,
};

/// Frame-grouped field of scalar `kind` with no time anchor and no segment sampling (a per-frame count, for example).
/// A frame finalizes once its essential fields have arrived, so a correlated field must be emitted into its group
/// before the group's essential fields are.
[[nodiscard]] constexpr StreamAggregationBinding FrameField(
	const ScalarKind kind, const FrameStreamEssentiality essentiality = FrameStreamEssentiality::Optional)
{
	return StreamAggregationBinding{
		.participation = StreamAggregationParticipation::Frame,
		.frameEssentiality = essentiality,
		.frameTimeAnchor = false,
		.segmentSampleEachEvent = false,
		.holdSemantics = false,
		.valueKind = kind,
		.enumId = 0,
	};
}
} // namespace aggb
} // namespace pmon::lin::msr

// FrameRecordCollector releases frames in GroupId order; incomplete heads flush after a hold timeout (default 1500 ms)
// with a warning. Future: grace window after essentials so optional frame streams can arrive before finalize;
// session/catalog may override provider essentiality. Other potential directions (not planned): present-start
// ordering, late GroupId staging via an adapter listener, MPSC queue + single consumer — see
// docs/MEASUREMENT_AND_METRICS_ARCHITECTURE.md (Aggregation layer, frame correlation).
