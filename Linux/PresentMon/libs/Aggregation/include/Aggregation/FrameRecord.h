// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Measurement/StreamEvent.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <unordered_map>

namespace pmon::lin::agg {
/// One correlated display frame from grouped frame streams plus latched segment samples.
struct FrameRecord
{
	std::size_t frameIndex = 0;
	/// Anchor time in milliseconds (from the provider-designated frame-time stream at completion).
	double frameAnchorTimeMs = 0.0;
	/// One sample per frame stream in the group (no overwrite within a group).
	std::unordered_map<pmon::lin::msr::StreamId, pmon::lin::msr::StreamPayload> frameFields;
	/// Segment streams latched to {@link frameAnchorTimeMs} at completion (and static export seeds).
	std::unordered_map<pmon::lin::msr::StreamId, pmon::lin::msr::StreamPayload> associatedMetrics;
};

[[nodiscard]] std::optional<double> FrameFieldScalar(const FrameRecord& record, pmon::lin::msr::StreamId streamId);

[[nodiscard]] std::optional<std::uint64_t> FrameFieldU64(const FrameRecord& record, pmon::lin::msr::StreamId streamId);

/// Legacy presentation helpers for tests and reports (lookup by subscribed stream id).
[[nodiscard]] std::optional<double> PresentStartMsForStream(const FrameRecord& record,
															pmon::lin::msr::StreamId streamId);
[[nodiscard]] std::optional<double> PresentEndMsForStreams(const FrameRecord& record,
														   pmon::lin::msr::StreamId endStreamId,
														   pmon::lin::msr::StreamId startStreamId,
														   pmon::lin::msr::StreamId timeInPresentStreamId);
} // namespace pmon::lin::agg
