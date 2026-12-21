// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Aggregation/FrameRecordCollector.h>

#include <Measurement/StreamEvent.h>
#include <spdlog/spdlog.h>

#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>

namespace pmon::lin::agg {
namespace msr = pmon::lin::msr;

void FrameRecordCollector::SetStreamAggregationBindings(
	std::unordered_map<std::uint32_t, msr::StreamAggregationBinding> streamIdToBinding)
{
	const std::lock_guard lock(eventMutex_);
	streamIdToBinding_ = std::move(streamIdToBinding);
	essentialFrameStreamIds_.clear();
	frameAnchorStreamId_.reset();
	for (const auto& [streamValue, binding] : streamIdToBinding_) {
		const msr::StreamId streamId{streamValue};
		if (binding.participation != msr::StreamAggregationParticipation::Frame) {
			continue;
		}
		if (binding.frameEssentiality == msr::FrameStreamEssentiality::Essential) {
			essentialFrameStreamIds_.insert(streamValue);
		}
		if (binding.frameTimeAnchor) {
			frameAnchorStreamId_ = streamId;
		}
	}
}

void FrameRecordCollector::SetStreamIdToCatalogId(std::unordered_map<std::uint32_t, std::string> streamIdToCatalogId)
{
	const std::lock_guard lock(eventMutex_);
	streamIdToCatalogId_ = std::move(streamIdToCatalogId);
}

void FrameRecordCollector::SetIncompleteFrameHoldTimeoutNs(const std::uint64_t timeoutNs)
{
	const std::lock_guard lock(eventMutex_);
	incompleteFrameHoldTimeoutNs_ = timeoutNs;
}

const msr::StreamAggregationBinding* FrameRecordCollector::BindingFor_(const msr::StreamId streamId) const
{
	const auto it = streamIdToBinding_.find(streamId.value);
	if (it == streamIdToBinding_.end()) {
		return nullptr;
	}
	return &it->second;
}

void FrameRecordCollector::ClearFrameRecordingState()
{
	const std::lock_guard lock(eventMutex_);
	pendingByGroupId_.clear();
	records_.clear();
	nextFrameIndex_ = 0;
}

void FrameRecordCollector::Clear()
{
	const std::lock_guard lock(eventMutex_);
	pendingByGroupId_.clear();
	records_.clear();
	nextFrameIndex_ = 0;
	segmentSampleHistory_.clear();
	staticAssociatedSeeds_.clear();
}

void FrameRecordCollector::MergeStaticHoldLastValues(
	const std::unordered_map<msr::StreamId, msr::StreamPayload>& staticValues)
{
	const std::lock_guard lock(eventMutex_);
	for (const auto& [streamId, payload] : staticValues) {
		staticAssociatedSeeds_[streamId] = payload;
	}
}

void FrameRecordCollector::SetFrameRecordingEnabled(const bool enabled)
{
	const std::lock_guard lock(eventMutex_);
	frameRecordingEnabled_ = enabled;
}

bool FrameRecordCollector::FrameRecordingEnabled() const
{
	const std::lock_guard lock(eventMutex_);
	return frameRecordingEnabled_;
}

void FrameRecordCollector::OnEvent(const msr::StreamEvent& event)
{
	const std::lock_guard lock(eventMutex_);
	HandleEvent(event);
}

std::vector<FrameRecord> FrameRecordCollector::Records() const
{
	const std::lock_guard lock(eventMutex_);
	return records_;
}

bool FrameRecordCollector::EssentialFrameStreamsSatisfied_(const PendingFrame_& pending) const
{
	if (essentialFrameStreamIds_.empty()) {
		return false;
	}
	for (const std::uint32_t essentialId : essentialFrameStreamIds_) {
		if (!pending.fields.contains(msr::StreamId{essentialId})) {
			return false;
		}
	}
	return true;
}

void FrameRecordCollector::TrimSegmentHistory_(std::deque<TimedSegmentSample_>& history) const
{
	const std::uint64_t retentionNs = incompleteFrameHoldTimeoutNs_ + kSegmentHistorySlackNs;
	const std::uint64_t newestNs = history.back().timestampNs.value;
	if (newestNs > retentionNs) {
		const std::uint64_t cutoffNs = newestNs - retentionNs;
		// Keep one sample at or before the cutoff: pop the front only while the next sample is also at or before it.
		while (history.size() >= 2 && history[1].timestampNs.value <= cutoffNs) {
			history.pop_front();
		}
	}
	while (history.size() > kMaxSegmentSamplesPerStream) {
		history.pop_front();
	}
}

void FrameRecordCollector::LatchSegmentSamples_(FrameRecord& record) const
{
	record.associatedMetrics = staticAssociatedSeeds_;
	const double anchorMs = record.frameAnchorTimeMs;
	for (const auto& [streamValue, binding] : streamIdToBinding_) {
		if (binding.participation != msr::StreamAggregationParticipation::Segment) {
			continue;
		}
		const msr::StreamId streamId{streamValue};
		const auto historyIt = segmentSampleHistory_.find(streamId);
		if (historyIt == segmentSampleHistory_.end() || historyIt->second.empty()) {
			continue;
		}
		const TimedSegmentSample_* best = nullptr;
		double bestDistance = 0.0;
		for (const TimedSegmentSample_& sample : historyIt->second) {
			const double sampleMs = static_cast<double>(sample.timestampNs.value) / 1e6;
			const double distance = std::abs(sampleMs - anchorMs);
			if (best == nullptr || distance < bestDistance) {
				best = &sample;
				bestDistance = distance;
			}
		}
		if (best != nullptr) {
			record.associatedMetrics[streamId] = best->payload;
		}
	}
}

void FrameRecordCollector::FinalizeFrame_(const std::uint32_t groupId, PendingFrame_& pending)
{
	FrameRecord record{};
	record.frameIndex = nextFrameIndex_++;
	record.frameFields = pending.fields;
	if (frameAnchorStreamId_) {
		if (const std::optional<double> anchor = FrameFieldScalar(record, *frameAnchorStreamId_)) {
			record.frameAnchorTimeMs = *anchor;
		}
	}
	LatchSegmentSamples_(record);
	records_.push_back(std::move(record));
	pendingByGroupId_.erase(groupId);
}

void FrameRecordCollector::LogIncompleteFrameWarning_(const std::uint32_t groupId, const PendingFrame_& pending) const
{
	std::string missingCatalogIds;
	for (const std::uint32_t essentialId : essentialFrameStreamIds_) {
		if (pending.fields.contains(msr::StreamId{essentialId})) {
			continue;
		}
		if (!missingCatalogIds.empty()) {
			missingCatalogIds += ", ";
		}
		const auto catalogIt = streamIdToCatalogId_.find(essentialId);
		if (catalogIt != streamIdToCatalogId_.end()) {
			missingCatalogIds += catalogIt->second;
		} else {
			missingCatalogIds += std::to_string(essentialId);
		}
	}
	const double holdMs = static_cast<double>(incompleteFrameHoldTimeoutNs_) / 1e6;
	spdlog::warn("frame collector: incomplete frame released after hold timeout group_id={} missing=[{}] hold_ms={}",
				 groupId, missingCatalogIds, holdMs);
}

void FrameRecordCollector::AdvanceReleaseQueue_(const msr::TimestampNs clockNs)
{
	while (!pendingByGroupId_.empty()) {
		auto headIt = pendingByGroupId_.begin();
		const std::uint32_t groupId = headIt->first;
		PendingFrame_& pending = headIt->second;
		if (EssentialFrameStreamsSatisfied_(pending)) {
			FinalizeFrame_(groupId, pending);
			continue;
		}
		const std::uint64_t clockValue = clockNs.value;
		const std::uint64_t firstValue = pending.firstEventNs.value;
		const std::uint64_t heldNs = clockValue >= firstValue ? clockValue - firstValue : 0;
		if (heldNs < incompleteFrameHoldTimeoutNs_) {
			break;
		}
		LogIncompleteFrameWarning_(groupId, pending);
		FinalizeFrame_(groupId, pending);
	}
}

void FrameRecordCollector::HandleEvent(const msr::StreamEvent& event)
{
	const msr::StreamAggregationBinding* binding = BindingFor_(event.streamId);
	if (binding == nullptr) {
		return;
	}

	if (binding->participation == msr::StreamAggregationParticipation::Segment) {
		if (binding->segmentSampleEachEvent) {
			auto& history = segmentSampleHistory_[event.streamId];
			history.push_back(TimedSegmentSample_{event.timestampNs, event.value});
			TrimSegmentHistory_(history);
		}
		if (frameRecordingEnabled_ && !pendingByGroupId_.empty()) {
			AdvanceReleaseQueue_(event.timestampNs);
		}
		return;
	}

	if (!frameRecordingEnabled_) {
		return;
	}
	if (event.groupId.value == 0) {
		return;
	}
	if (binding->segmentSampleEachEvent) {
		if (const std::optional<double> scalar = msr::StreamPayloadAsDouble(event.value)) {
			(void)scalar;
			// Segment rollups for frame streams are handled by SegmentSummaryAccumulator.
		}
	}

	auto& pending = pendingByGroupId_[event.groupId.value];
	if (pending.fields.contains(event.streamId)) {
		const auto catalogIt = streamIdToCatalogId_.find(event.streamId.value);
		spdlog::debug("frame collector: ignoring duplicate frame field stream_id={} catalog={}", event.streamId.value,
					  catalogIt != streamIdToCatalogId_.end() ? catalogIt->second : "?");
		return;
	}
	const bool firstField = pending.fields.empty();
	pending.fields.emplace(event.streamId, event.value);
	if (firstField) {
		pending.firstEventNs = event.timestampNs;
	}
	AdvanceReleaseQueue_(event.timestampNs);
}
} // namespace pmon::lin::agg
