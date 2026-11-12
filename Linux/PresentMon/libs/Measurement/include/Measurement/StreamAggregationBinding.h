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

/// Provider-declared aggregation semantics (propagated with catalog; session may override later).
struct StreamAggregationBinding
{
	StreamAggregationParticipation participation = StreamAggregationParticipation::Segment;
	FrameStreamEssentiality frameEssentiality = FrameStreamEssentiality::Essential;
	/// When true (frame streams only), {@link agg::FrameRecord::frameAnchorTimeMs} uses this stream's scalar payload.
	bool frameTimeAnchor = false;
	/// When true, each event is also observed for segment {@link StreamStats} (e.g. per-frame duration samples).
	bool segmentSampleEachEvent = false;
};

namespace aggb {
inline constexpr StreamAggregationBinding kSegmentDefault{
	.participation = StreamAggregationParticipation::Segment,
	.frameEssentiality = FrameStreamEssentiality::Essential,
	.frameTimeAnchor = false,
	.segmentSampleEachEvent = true,
};

inline constexpr StreamAggregationBinding kFrameEssential{
	.participation = StreamAggregationParticipation::Frame,
	.frameEssentiality = FrameStreamEssentiality::Essential,
	.frameTimeAnchor = false,
	.segmentSampleEachEvent = false,
};

inline constexpr StreamAggregationBinding kFrameEssentialAnchor{
	.participation = StreamAggregationParticipation::Frame,
	.frameEssentiality = FrameStreamEssentiality::Essential,
	.frameTimeAnchor = true,
	.segmentSampleEachEvent = false,
};

inline constexpr StreamAggregationBinding kFrameEssentialSegmentSample{
	.participation = StreamAggregationParticipation::Frame,
	.frameEssentiality = FrameStreamEssentiality::Essential,
	.frameTimeAnchor = false,
	.segmentSampleEachEvent = true,
};

/// Group-correlated frame field that may be absent while still contributing emitted values to segment statistics.
inline constexpr StreamAggregationBinding kFrameOptionalSegmentSample{
	.participation = StreamAggregationParticipation::Frame,
	.frameEssentiality = FrameStreamEssentiality::Optional,
	.frameTimeAnchor = false,
	.segmentSampleEachEvent = true,
};
} // namespace aggb
} // namespace pmon::lin::msr

// FrameRecordCollector releases frames in GroupId order; incomplete heads flush after a hold timeout (default 1500 ms)
// with a warning. Future: grace window after essentials so optional frame streams can arrive before finalize;
// session/catalog may override provider essentiality. Other potential directions (not planned): present-start
// ordering, late GroupId staging via an adapter listener, MPSC queue + single consumer — see
// docs/MEASUREMENT_AND_METRICS_ARCHITECTURE.md (Aggregation layer, frame correlation).
