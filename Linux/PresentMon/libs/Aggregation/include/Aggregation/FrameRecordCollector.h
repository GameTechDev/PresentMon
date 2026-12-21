// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Aggregation/FrameRecord.h>
#include <Measurement/IEventSink.h>
#include <Measurement/StreamAggregationBinding.h>
#include <Measurement/StreamEvent.h>

#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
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
	[[nodiscard]] std::vector<FrameRecord> Records() const;
	void ClearFrameRecordingState();
	void Clear();
	void MergeStaticHoldLastValues(
		const std::unordered_map<pmon::lin::msr::StreamId, pmon::lin::msr::StreamPayload>& staticValues);
	/// Toggles frame recording. Call with present ingest paused (StreamCoordinator::WithPresentIngestPaused), so no
	/// present is partly emitted at the toggle.
	void SetFrameRecordingEnabled(bool enabled);
	/// Reports whether frame-participating events are currently recorded.
	[[nodiscard]] bool FrameRecordingEnabled() const;
	/// Overrides hold timeout before incomplete frames flush (default 1500 ms); for unit tests.
	void SetIncompleteFrameHoldTimeoutNs(std::uint64_t timeoutNs);
private:
	struct PendingFrame_
	{
		pmon::lin::msr::TimestampNs firstEventNs{};
		std::unordered_map<pmon::lin::msr::StreamId, pmon::lin::msr::StreamPayload> fields;
	};

	struct TimedSegmentSample_
	{
		pmon::lin::msr::TimestampNs timestampNs{};
		pmon::lin::msr::StreamPayload payload;
	};

	void HandleEvent(const pmon::lin::msr::StreamEvent& event);
	void AdvanceReleaseQueue_(pmon::lin::msr::TimestampNs clockNs);
	[[nodiscard]] bool EssentialFrameStreamsSatisfied_(const PendingFrame_& pending) const;
	void FinalizeFrame_(std::uint32_t groupId, PendingFrame_& pending);
	void LogIncompleteFrameWarning_(std::uint32_t groupId, const PendingFrame_& pending) const;
	void LatchSegmentSamples_(FrameRecord& record) const;
	[[nodiscard]] const pmon::lin::msr::StreamAggregationBinding* BindingFor_(pmon::lin::msr::StreamId streamId) const;

	std::unordered_map<std::uint32_t, pmon::lin::msr::StreamAggregationBinding> streamIdToBinding_;
	std::unordered_map<std::uint32_t, std::string> streamIdToCatalogId_;
	std::unordered_set<std::uint32_t> essentialFrameStreamIds_;
	std::optional<pmon::lin::msr::StreamId> frameAnchorStreamId_;
	std::map<std::uint32_t, PendingFrame_> pendingByGroupId_;
	std::unordered_map<pmon::lin::msr::StreamId, std::deque<TimedSegmentSample_>> segmentSampleHistory_;
	std::unordered_map<pmon::lin::msr::StreamId, pmon::lin::msr::StreamPayload> staticAssociatedSeeds_;
	std::vector<FrameRecord> records_;
	std::size_t nextFrameIndex_ = 0;
	bool frameRecordingEnabled_ = false;
	std::uint64_t incompleteFrameHoldTimeoutNs_ = kDefaultIncompleteFrameHoldTimeoutNs;

	static constexpr std::uint64_t kDefaultIncompleteFrameHoldTimeoutNs = 1'500'000'000ULL;
	/// Extra history kept beyond the hold timeout: a present's anchor time can precede the arrival of its first
	/// event by the time spent inside the present call.
	static constexpr std::uint64_t kSegmentHistorySlackNs = 1'000'000'000ULL;
	/// Hard cap on samples kept per stream (memory bound only; retention is by age). Covers the default retention
	/// at the fastest supported poll period (2.5 ms) with margin.
	static constexpr std::size_t kMaxSegmentSamplesPerStream = 4096;

	/// Drops samples too old to be the nearest sample to any frame still pending. Samples are kept by age (hold
	/// timeout plus slack), independent of the poll period, and the newest sample at or before the age cutoff is kept
	/// as the boundary sample so an anchor at the cutoff still finds its nearest neighbor.
	void TrimSegmentHistory_(std::deque<TimedSegmentSample_>& history) const;

	/// Serializes collector configuration, event mutation, and snapshots.
	mutable std::mutex eventMutex_;
};
} // namespace pmon::lin::agg
