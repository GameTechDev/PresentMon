// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Aggregation/FrameRecord.h>
#include <Measurement/IEventSink.h>
#include <Measurement/StreamAggregationBinding.h>
#include <Measurement/StreamEvent.h>

#include <cstdint>
#include <deque>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace pmon::lin::agg {
class FrameRecordCollector final : public pmon::lin::msr::IEventSink
{
public:
	FrameRecordCollector() = default;

	void SetStreamAggregationBindings(
		std::unordered_map<std::uint32_t, pmon::lin::msr::StreamAggregationBinding> streamIdToBinding);
	void SetStreamIdToCatalogId(std::unordered_map<std::uint32_t, std::string> streamIdToCatalogId);

	void OnEvent(const pmon::lin::msr::StreamEvent& event) override;
	[[nodiscard]] const std::vector<FrameRecord>& Records() const { return records_; }
	void ClearFrameRecordingState();
	void Clear();
	void MergeStaticHoldLastValues(
		const std::unordered_map<pmon::lin::msr::StreamId, pmon::lin::msr::StreamPayload>& staticValues);
	void SetFrameRecordingEnabled(bool enabled);
	[[nodiscard]] bool FrameRecordingEnabled() const { return frameRecordingEnabled_; }
private:
	struct PendingFrame_
	{
		std::unordered_map<pmon::lin::msr::StreamId, pmon::lin::msr::StreamPayload> fields;
	};

	struct TimedSegmentSample_
	{
		pmon::lin::msr::TimestampNs timestampNs{};
		pmon::lin::msr::StreamPayload payload;
	};

	void HandleEvent(const pmon::lin::msr::StreamEvent& event);
	void TryFinalizeGroup_(std::uint32_t groupId);
	[[nodiscard]] bool EssentialFrameStreamsSatisfied_(const PendingFrame_& pending) const;
	void FinalizeFrame_(std::uint32_t groupId, PendingFrame_& pending);
	void LatchSegmentSamples_(FrameRecord& record) const;
	[[nodiscard]] const pmon::lin::msr::StreamAggregationBinding* BindingFor_(pmon::lin::msr::StreamId streamId) const;

	std::unordered_map<std::uint32_t, pmon::lin::msr::StreamAggregationBinding> streamIdToBinding_;
	std::unordered_map<std::uint32_t, std::string> streamIdToCatalogId_;
	std::unordered_set<std::uint32_t> essentialFrameStreamIds_;
	std::optional<pmon::lin::msr::StreamId> frameAnchorStreamId_;
	std::unordered_map<std::uint32_t, PendingFrame_> pendingByGroupId_;
	std::unordered_map<pmon::lin::msr::StreamId, std::deque<TimedSegmentSample_>> segmentSampleHistory_;
	std::unordered_map<pmon::lin::msr::StreamId, pmon::lin::msr::StreamPayload> staticAssociatedSeeds_;
	std::vector<FrameRecord> records_;
	std::size_t nextFrameIndex_ = 0;
	bool frameRecordingEnabled_ = false;

	static constexpr std::size_t kMaxSegmentSamplesPerStream = 256;
};
} // namespace pmon::lin::agg
