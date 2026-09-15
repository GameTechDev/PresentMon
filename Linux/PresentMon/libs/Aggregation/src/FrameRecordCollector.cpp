// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Aggregation/FrameRecordCollector.h>

#include <Measurement/StreamEvent.h>
#include <spdlog/spdlog.h>

#include <cmath>
#include <cstdint>
#include <optional>
#include <utility>

namespace pmon::lin::agg {
namespace msr = pmon::lin::msr;

void FrameRecordCollector::SetStreamAggregationBindings(
	std::unordered_map<std::uint32_t, msr::StreamAggregationBinding> streamIdToBinding)
{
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
	streamIdToCatalogId_ = std::move(streamIdToCatalogId);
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
	pendingByGroupId_.clear();
	records_.clear();
	nextFrameIndex_ = 0;
}

void FrameRecordCollector::Clear()
{
	ClearFrameRecordingState();
	segmentSampleHistory_.clear();
	staticAssociatedSeeds_.clear();
}

void FrameRecordCollector::MergeStaticHoldLastValues(
	const std::unordered_map<msr::StreamId, msr::StreamPayload>& staticValues)
{
	for (const auto& [streamId, payload] : staticValues) {
		staticAssociatedSeeds_[streamId] = payload;
	}
}

void FrameRecordCollector::SetFrameRecordingEnabled(const bool enabled) { frameRecordingEnabled_ = enabled; }

void FrameRecordCollector::OnEvent(const msr::StreamEvent& event) { HandleEvent(event); }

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

void FrameRecordCollector::TryFinalizeGroup_(const std::uint32_t groupId)
{
	const auto it = pendingByGroupId_.find(groupId);
	if (it == pendingByGroupId_.end()) {
		return;
	}
	if (!EssentialFrameStreamsSatisfied_(it->second)) {
		return;
	}
	FinalizeFrame_(groupId, it->second);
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
			while (history.size() > kMaxSegmentSamplesPerStream) {
				history.pop_front();
			}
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
	pending.fields.emplace(event.streamId, event.value);
	TryFinalizeGroup_(event.groupId.value);
}
} // namespace pmon::lin::agg
