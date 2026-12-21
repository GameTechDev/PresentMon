// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Aggregation/SegmentSummary.h>
#include <Measurement/IEventSink.h>
#include <Measurement/StreamAggregationBinding.h>

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

namespace pmon::lin::agg {
class SegmentSummaryAccumulator final : public pmon::lin::msr::IEventSink
{
public:
	SegmentSummaryAccumulator();
	~SegmentSummaryAccumulator() override;

	void SetStreamAggregationBindings(
		std::unordered_map<std::uint32_t, pmon::lin::msr::StreamAggregationBinding> streamIdToBinding);
	void SetStreamIdToCatalogId(std::unordered_map<std::uint32_t, std::string> streamIdToCatalogId);
	void SetStreamIdToValueFormat(
		std::unordered_map<std::uint32_t, pmon::lin::msr::StreamValueFormat> streamIdToValueFormat);
	void Clear();
	/// Toggles observation. Call with present ingest paused (StreamCoordinator::WithPresentIngestPaused), in the same
	/// pause as the frame collector toggle.
	void SetRecordingEnabled(bool enabled);
	void SetSessionWallSeconds(double seconds);
	void SetCompletedFrameCount(std::size_t count);
	void OnEvent(const pmon::lin::msr::StreamEvent& event) override;
	[[nodiscard]] SegmentSummary BuildSummary() const;
private:
	struct RollupsState_;

	void Observe_(pmon::lin::msr::StreamId streamId, double value);
	[[nodiscard]] const pmon::lin::msr::StreamAggregationBinding* BindingFor_(pmon::lin::msr::StreamId streamId) const;

	std::unordered_map<std::uint32_t, pmon::lin::msr::StreamAggregationBinding> streamIdToBinding_;
	std::unordered_map<std::uint32_t, std::string> streamIdToCatalogId_;
	std::unordered_map<std::uint32_t, pmon::lin::msr::StreamValueFormat> streamIdToValueFormat_;
	std::unique_ptr<RollupsState_> rollups_;
	double sessionWallSeconds_ = 0.0;
	std::size_t completedFrameCount_ = 0;
	bool recordingEnabled_ = false;
	/// Serializes configuration, event mutation, and summary snapshots.
	mutable std::mutex eventMutex_;
};
} // namespace pmon::lin::agg
