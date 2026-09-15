// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Session/CaptureSessionConfig.h>

#include <Aggregation/FrameRecordCollector.h>
#include <Aggregation/SegmentSummaryAccumulator.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <unordered_map>

namespace pmon::lin::ses {
class CaptureSessionWorkload;

/// One capture segment: owns frame collection and summary accumulation (separate coordinator subscriptions).
class CaptureSessionSegment
{
public:
	void BeginRecording(CaptureSessionWorkload& workload);
	void EndRecording();
	void MergeStaticExportSeeds(
		const std::unordered_map<pmon::lin::msr::StreamId, pmon::lin::msr::StreamPayload>& staticValues);
	[[nodiscard]] std::size_t FinalizeAndWrite(CaptureSessionWorkload& workload, const CaptureSessionConfig& config,
											   int64_t segmentStartNs, int64_t endNs,
											   std::optional<unsigned> segmentIndex = std::nullopt);

	[[nodiscard]] agg::FrameRecordCollector& FrameEventSink() { return *frameCollector_; }
	[[nodiscard]] agg::SegmentSummaryAccumulator& SummaryEventSink() { return *summaryAccumulator_; }
	void BindStreamCatalog(
		std::unordered_map<std::uint32_t, std::string> streamIdToCatalogId,
		std::unordered_map<std::uint32_t, pmon::lin::msr::StreamAggregationBinding> streamIdToAggregationBinding,
		std::unordered_map<std::uint32_t, pmon::lin::msr::StreamValueFormat> streamIdToValueFormat);

	CaptureSessionSegment();
	CaptureSessionSegment(const CaptureSessionSegment&) = delete;
	CaptureSessionSegment& operator=(const CaptureSessionSegment&) = delete;
	CaptureSessionSegment(CaptureSessionSegment&&) noexcept = default;
	CaptureSessionSegment& operator=(CaptureSessionSegment&&) noexcept = default;
	~CaptureSessionSegment() = default;
private:
	std::unique_ptr<agg::FrameRecordCollector> frameCollector_;
	std::unique_ptr<agg::SegmentSummaryAccumulator> summaryAccumulator_;
	int64_t recordingStartNs_ = 0;
};
} // namespace pmon::lin::ses
