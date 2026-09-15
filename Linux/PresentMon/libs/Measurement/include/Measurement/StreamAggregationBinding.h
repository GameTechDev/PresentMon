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
} // namespace aggb
} // namespace pmon::lin::msr

// Future enhancements (not implemented):
// - Retire/drop in-progress frames held longer than a timeout (e.g. 500 ms or N frames) when an essential event
//   never arrives, so stalled groups cannot block frame CSV output indefinitely.
// - After all essential frame events are received, hold completion for a grace window (milliseconds or frame count)
//   so optional frame streams can arrive before finalize; session/catalog may override provider essentiality.
