// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "SegmentIpcEvent.h"

#include <algorithm>
#include <cstdint>
#include <format>
#include <string>
#include <utility>

namespace pmon::lin::ses {
using namespace util;

namespace {
/// Unread socket backlog above which imminent loss is reported as a warning.
constexpr uint64_t kRecorderBacklogBytesMax = 8192;

/// Growth of a counter since its baseline. Saturates at zero: some counters can drop between samples (for example a
/// reordered frame's sequence gap is retracted), and an unsigned wrap would report a delta near 2^64.
[[nodiscard]] uint64_t CounterDelta_(const uint64_t value, const uint64_t baseline)
{
	return value >= baseline ? value - baseline : 0;
}
} // namespace

SegmentIpcCounters CaptureSegmentIpcCounters(const ipc::RecorderReactorSnapshot& reactor,
											 const msr::present::FrameChannelStats& frame)
{
	SegmentIpcCounters counters{
		.accepted = reactor.accepted,
		.peerRejected = reactor.peerRejected,
		.rejectedProtocol = reactor.rejectedProtocol,
		.rejectedBuild = reactor.rejectedBuild,
		.rejectedChannel = reactor.rejectedChannel,
		.protocolErrors = reactor.protocolErrors,
		.unknownMessages = reactor.unknownMessages,
		.malformed = reactor.malformed,
		.oversized = reactor.oversized,
		.frameSequenceGaps = reactor.frame.sequenceGaps,
		.overlaySendsDropped = reactor.overlay.sendsDropped,
		.presentsReceived = frame.presentsReceived,
		.presentsIngested = frame.presentsIngested,
		.presentsFiltered = frame.presentsFiltered,
		.presentsFailed = frame.presentsFailed,
		.denylistedPresents = frame.arbiter.denylistedPresents,
		.locks = frame.arbiter.locks,
		.layerReportedDrops = frame.layerReportedDrops,
		.undeliveredRecords = frame.undeliveredRecords,
	};
	counters.undeliveredByType = frame.undeliveredByType;
	counters.pids.reserve(frame.pids.size());
	for (const msr::present::FramePidStats& pid : frame.pids) {
		counters.pids.push_back(SegmentIpcPidCounters{
			.pid = pid.pid, .presentsReceived = pid.presentsReceived, .presentsIngested = pid.presentsIngested});
	}
	return counters;
}

SegmentIpcEvent BuildSegmentIpcEvent(const SegmentIpcContext& context, const ipc::RecorderReactorSnapshot& reactor,
									 const msr::present::FrameChannelStats& frame,
									 const std::optional<SegmentOverlayStats>& overlay,
									 const SegmentIpcCounters& baseline)
{
	const SegmentIpcCounters now = CaptureSegmentIpcCounters(reactor, frame);

	// Growth of each health counter over the interval; each is reused for its field and for the severity.
	const uint64_t accepted = CounterDelta_(now.accepted, baseline.accepted);
	const uint64_t peerRejected = CounterDelta_(now.peerRejected, baseline.peerRejected);
	const uint64_t rejectedProtocol = CounterDelta_(now.rejectedProtocol, baseline.rejectedProtocol);
	const uint64_t rejectedBuild = CounterDelta_(now.rejectedBuild, baseline.rejectedBuild);
	const uint64_t rejectedChannel = CounterDelta_(now.rejectedChannel, baseline.rejectedChannel);
	const uint64_t protocolErrors = CounterDelta_(now.protocolErrors, baseline.protocolErrors);
	const uint64_t layerReportedDrops = CounterDelta_(now.layerReportedDrops, baseline.layerReportedDrops);
	const uint64_t undeliveredRecords = CounterDelta_(now.undeliveredRecords, baseline.undeliveredRecords);
	const uint64_t sequenceGaps = CounterDelta_(now.frameSequenceGaps, baseline.frameSequenceGaps);
	const uint64_t overlaySendsDropped = CounterDelta_(now.overlaySendsDropped, baseline.overlaySendsDropped);
	const uint64_t maxQueuedBytes = reactor.frame.maxQueuedBytes;

	// Per declared type, only types that dropped during the interval; keys are the message type in hex.
	diag::LogFields undeliveredFields;
	for (const ipc::UndeliveredTypeCount& type : now.undeliveredByType) {
		// A type declared inside the interval has no baseline entry, so its whole count is the growth.
		const auto previous =
			std::ranges::find(baseline.undeliveredByType, type.messageType, &ipc::UndeliveredTypeCount::messageType);
		const uint64_t before = previous != baseline.undeliveredByType.end() ? previous->records : 0;
		const uint64_t delta = CounterDelta_(type.records, before);
		if (delta != 0) {
			const std::string key = std::format("0x{:04x}", type.messageType);
			undeliveredFields.Add(key, delta);
		}
	}
	const std::string undeliveredByType = '{' + undeliveredFields.JsonBody() + '}';

	// Render per-pid objects through LogFields so nested values follow the event's JSON rules.
	std::string framePids = "[";
	for (const SegmentIpcPidCounters& pid : now.pids) {
		// A pid first seen inside the interval has no baseline entry, so its whole count is the growth.
		const auto previous = std::ranges::find(baseline.pids, pid.pid, &SegmentIpcPidCounters::pid);
		const SegmentIpcPidCounters before = previous != baseline.pids.end() ? *previous : SegmentIpcPidCounters{};
		if (framePids.size() > 1) {
			framePids += ',';
		}
		const diag::LogFields pidFields =
			diag::LogFields{}
				.Add("pid", pid.pid)
				.Add("presents_received", CounterDelta_(pid.presentsReceived, before.presentsReceived))
				.Add("presents_ingested", CounterDelta_(pid.presentsIngested, before.presentsIngested));
		framePids += '{' + pidFields.JsonBody() + '}';
	}
	framePids += ']';

	diag::LogFields fields;
	if (context.segmentIndex) {
		fields.Add("segment_index", *context.segmentIndex);
	} else {
		fields.AddJson("segment_index", "null");
	}
	fields.Add("frames_written", context.framesWritten).Add("wall_s", context.wallSeconds);
	if (context.lockedPid) {
		fields.Add("locked_pid", *context.lockedPid);
	} else {
		fields.AddJson("locked_pid", "null");
	}
	fields.Add("lock_mode", msr::present::PresenterLockModeToken(frame.arbiter.lockMode))
		.Add("locks", CounterDelta_(now.locks, baseline.locks))
		.Add("accepted", accepted)
		.Add("peer_rejected", peerRejected)
		.Add("rejected_protocol", rejectedProtocol)
		.Add("rejected_build", rejectedBuild)
		.Add("rejected_channel", rejectedChannel)
		.Add("protocol_errors", protocolErrors)
		.Add("unknown_messages", CounterDelta_(now.unknownMessages, baseline.unknownMessages))
		.Add("malformed", CounterDelta_(now.malformed, baseline.malformed))
		.Add("oversized", CounterDelta_(now.oversized, baseline.oversized))
		.Add("frame_connections", frame.connections)
		.Add("presents_received", CounterDelta_(now.presentsReceived, baseline.presentsReceived))
		.Add("presents_ingested", CounterDelta_(now.presentsIngested, baseline.presentsIngested))
		.Add("presents_filtered", CounterDelta_(now.presentsFiltered, baseline.presentsFiltered))
		.Add("presents_failed", CounterDelta_(now.presentsFailed, baseline.presentsFailed))
		.Add("denylisted_presents", CounterDelta_(now.denylistedPresents, baseline.denylistedPresents))
		.Add("layer_reported_drops", layerReportedDrops)
		.Add("undelivered_records", undeliveredRecords)
		.AddJson("undelivered_by_type", undeliveredByType)
		.Add("sequence_gaps", sequenceGaps)
		.Add("max_queued_bytes", maxQueuedBytes)
		.AddJson("frame_pids", framePids)
		.Add("overlay_connections", overlay ? overlay->connections : 0)
		.Add("overlay_sends_dropped", overlaySendsDropped)
		.Add("overlay_presenter_pid", overlay ? overlay->presenterPid : 0);

	const bool rejected = peerRejected != 0 || rejectedProtocol != 0 || rejectedBuild != 0 || rejectedChannel != 0;
	const bool warning = layerReportedDrops != 0 || overlaySendsDropped != 0 || sequenceGaps != 0 || rejected ||
						 protocolErrors != 0 || maxQueuedBytes > kRecorderBacklogBytesMax;
	return SegmentIpcEvent{
		.level = warning ? log::Level::Warn : log::Level::Info,
		.fields = std::move(fields),
	};
}
} // namespace pmon::lin::ses
