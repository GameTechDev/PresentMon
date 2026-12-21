// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Ipc/IpcSnapshot.h>
#include <CommonUtilities/diag/LogFields.h>
#include <CommonUtilities/log/LogLevel.h>
#include <Measurement/Present/FrameChannelHandler.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace pmon::lin::ses {
/// Overlay values needed by the segment IPC event without exposing OverlayRecorder internals.
struct SegmentOverlayStats
{
	/// Overlay connections accepted over the recorder lifetime.
	uint64_t connections = 0;
	/// Current overlay locked presenter, or zero when no presenter is locked.
	uint32_t presenterPid = 0;
};

/// Segment-specific values combined with IPC health deltas and current connection state.
struct SegmentIpcContext
{
	/// Zero-based segment index, or null when the capture has no numbered segments.
	std::optional<unsigned> segmentIndex{};
	/// Number of frame rows written for the segment.
	std::size_t framesWritten = 0;
	/// Segment recording duration in seconds.
	double wallSeconds = 0.;
	/// Presenter pid locked at segment end, or null when no presenter was locked.
	std::optional<int> lockedPid{};
};

/// Monotonic present counters of one Frame-channel process.
struct SegmentIpcPidCounters
{
	/// Process id the counters belong to.
	uint32_t pid = 0;
	/// Presents received from the process.
	uint64_t presentsReceived = 0;
	/// Presents from the process routed to measurement.
	uint64_t presentsIngested = 0;
};

/// Monotonic recorder counters whose growth over an interval is reported as that interval's IPC health. Every value
/// only ever increases, so an interval's activity is the difference between two captures.
struct SegmentIpcCounters
{
	/// Connections accepted by the listener.
	uint64_t accepted = 0;
	/// Connections rejected before Hello (peer credentials).
	uint64_t peerRejected = 0;
	/// Hellos rejected for protocol version, build, and channel.
	uint64_t rejectedProtocol = 0;
	uint64_t rejectedBuild = 0;
	uint64_t rejectedChannel = 0;
	/// Connections closed for protocol violations, and the unknown, malformed, and oversized subsets.
	uint64_t protocolErrors = 0;
	uint64_t unknownMessages = 0;
	uint64_t malformed = 0;
	uint64_t oversized = 0;
	/// Receive-sequence gaps across every Frame connection (eviction-proof).
	uint64_t frameSequenceGaps = 0;
	/// Queued sends dropped across every Overlay connection (eviction-proof).
	uint64_t overlaySendsDropped = 0;
	/// Frame presents received, routed to measurement, filtered by the arbiter, and failed.
	uint64_t presentsReceived = 0;
	uint64_t presentsIngested = 0;
	uint64_t presentsFiltered = 0;
	uint64_t presentsFailed = 0;
	/// Presents from denylisted processes seen while waiting for a lock.
	uint64_t denylistedPresents = 0;
	/// Presenter locks taken.
	uint64_t locks = 0;
	/// Loss the graphics runtimes reported through Dropped records.
	uint64_t layerReportedDrops = 0;
	/// Records of declared types dropped for lack of a live handler, in total and per message type (eviction-proof).
	uint64_t undeliveredRecords = 0;
	std::vector<ipc::UndeliveredTypeCount> undeliveredByType{};
	/// Per-process present counters, in first-seen order.
	std::vector<SegmentIpcPidCounters> pids{};
};

/// Fully built segment.ipc event payload and its severity.
struct SegmentIpcEvent
{
	/// Severity selected from loss, rejection, protocol, and backlog counters.
	util::log::Level level = util::log::Level::Info;
	/// Flat structured fields attached to the event.
	util::diag::LogFields fields{};
};

/// Extracts the monotonic counters of one reactor snapshot and Frame-channel stats pair.
[[nodiscard]] SegmentIpcCounters CaptureSegmentIpcCounters(const ipc::RecorderReactorSnapshot& reactor,
														   const msr::present::FrameChannelStats& frame);

/// Builds the segment.ipc event without logging or reading mutable recorder state. Counters are reported as growth
/// since `baseline`; connection counts, lock mode, and the backlog peak are reported as their current values.
[[nodiscard]] SegmentIpcEvent BuildSegmentIpcEvent(const SegmentIpcContext& context,
												   const ipc::RecorderReactorSnapshot& reactor,
												   const msr::present::FrameChannelStats& frame,
												   const std::optional<SegmentOverlayStats>& overlay,
												   const SegmentIpcCounters& baseline);
} // namespace pmon::lin::ses
