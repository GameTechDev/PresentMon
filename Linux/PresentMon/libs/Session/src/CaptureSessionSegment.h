// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Session/CaptureSessionConfig.h>

#include <Aggregation/FrameRecordCollector.h>
#include <Aggregation/SegmentSummaryAccumulator.h>

#include <cstdint>
#include <optional>
#include <unordered_map>

namespace pmon::lin::ses {
class CaptureSessionWorkload;

/// One capture segment that owns frame and summary aggregation state for a workload episode.
class CaptureSessionSegment
{
public:
	/// Constructs an empty, non-recording segment.
	CaptureSessionSegment() = default;
	/// Destroys the owned aggregation state.
	~CaptureSessionSegment() = default;

	CaptureSessionSegment(const CaptureSessionSegment&) = delete;
	CaptureSessionSegment& operator=(const CaptureSessionSegment&) = delete;

	[[nodiscard]] pmon::lin::agg::FrameRecordCollector& FrameCollector() { return frameCollector_; }
	[[nodiscard]] pmon::lin::agg::SegmentSummaryAccumulator& SummaryAccumulator() { return summaryAccumulator_; }
	[[nodiscard]] const pmon::lin::agg::FrameRecordCollector& FrameCollector() const { return frameCollector_; }
	[[nodiscard]] const pmon::lin::agg::SegmentSummaryAccumulator& SummaryAccumulator() const
	{
		return summaryAccumulator_;
	}
	/// Clears prior segment state, seeds static values, and starts both aggregation consumers.
	void BeginRecording(CaptureSessionWorkload& workload);
	/// Stops both aggregation consumers at one event boundary, with present ingest paused.
	void EndRecording(CaptureSessionWorkload& workload);
	/// Merges static hold-last values into the frame collector.
	void MergeStaticExportSeeds(
		const std::unordered_map<pmon::lin::msr::StreamId, pmon::lin::msr::StreamPayload>& staticValues);
	/// Stops recording, snapshots one coherent frame set, and writes frame and summary outputs.
	/// Returns the presents collected in the window (before CSV filtering) for the no-presents check; the summary
	/// and segment IPC report the CSV row count instead.
	[[nodiscard]] std::size_t FinalizeAndWrite(CaptureSessionWorkload& workload, const CaptureSessionConfig& config,
											   int64_t segmentStartNs, int64_t endNs,
											   std::optional<unsigned> segmentIndex = std::nullopt);
	/// Reports whether this segment currently accepts frame events for recording.
	[[nodiscard]] bool RecordingEnabled() const;
	/// Replaces stream metadata used by both aggregation consumers.
	void BindStreamCatalog(
		std::unordered_map<std::uint32_t, std::string> streamIdToCatalogId,
		std::unordered_map<std::uint32_t, pmon::lin::msr::StreamAggregationBinding> streamIdToAggregationBinding,
		std::unordered_map<std::uint32_t, pmon::lin::msr::StreamValueFormat> streamIdToValueFormat);
private:
	/// Builds frame records and associated hold-last values.
	agg::FrameRecordCollector frameCollector_;
	/// Builds segment-level stream statistics.
	agg::SegmentSummaryAccumulator summaryAccumulator_;
	/// Monotonic recording start retained for segment timing state.
	int64_t recordingStartNs_ = 0;
};
} // namespace pmon::lin::ses
