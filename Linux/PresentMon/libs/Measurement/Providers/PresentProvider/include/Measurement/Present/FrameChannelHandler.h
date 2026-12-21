// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Measurement/IPresentSource.h>
#include <Measurement/Present/PresentProto.h>
#include <Measurement/Present/PresenterArbiter.h>

#include <Ipc/RecorderReactor.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <vector>

namespace pmon::lin::msr::present {
/// Present counters of one producing process (recorder lifetime, bounded table).
struct FramePidStats
{
	uint32_t pid = 0;
	/// Presents received from the process, and the ones routed to measurement.
	uint64_t presentsReceived = 0;
	uint64_t presentsIngested = 0;
	/// Contexts and surfaces the process reported.
	uint64_t contexts = 0;
	uint64_t surfaces = 0;
};

/// Frame channel counters (recorder lifetime).
struct FrameChannelStats
{
	/// Frame connections accepted, and the ones open now.
	uint64_t connections = 0;
	uint64_t openConnections = 0;
	uint64_t contextsObserved = 0;
	uint64_t surfacesObserved = 0;
	uint64_t surfacesDestroyed = 0;
	uint64_t presentsReceived = 0;
	/// Presents routed to measurement, filtered by the arbiter, and received before measurement was bound.
	uint64_t presentsIngested = 0;
	uint64_t presentsFiltered = 0;
	uint64_t presentsWithoutHandler = 0;
	/// Presents from the accepted presenter that failed (not Presented or Suboptimal) and were not ingested.
	uint64_t presentsFailed = 0;
	/// Loss the producers reported (Dropped records) and the number of reports.
	uint64_t layerReportedDrops = 0;
	uint64_t dropReports = 0;
	/// Records of declared types dropped for lack of a live handler: the total, and each declared type's count.
	uint64_t undeliveredRecords = 0;
	std::vector<ipc::UndeliveredTypeCount> undeliveredByType{};
	/// Test-only ingest stall in effect (PMON_TEST_IPC_STALL_MS).
	int testStallMs = 0;
	/// Presenter selection.
	PresenterArbiterStats arbiter{};
	/// Per-process counters, in first-seen order (at most kMaxTrackedPids).
	std::vector<FramePidStats> pids{};
};

/** Recorder side of the Frame channel: decodes the API-neutral present events of every connected graphics injection
 * runtime, lets the PresenterArbiter select the presenter workload, and hands accepted presents to the
 * measurement provider through IPresentSource. Runs on the reactor's I/O thread; accessors are thread-safe. */
class FrameChannelHandler final : public ipc::IChannelHandler, public IPresentSource
{
public:
	/// Most processes tracked in FrameChannelStats::pids.
	static constexpr std::size_t kMaxTrackedPids = 64;

	/// Creates the handler; `testStallMs` > 0 sleeps after every record (test knob, normally from the env).
	explicit FrameChannelHandler(int testStallMs = TestStallMsFromEnv());

	/// PMON_TEST_IPC_STALL_MS as milliseconds (0 when unset or invalid).
	[[nodiscard]] static int TestStallMsFromEnv();
	/// Presenter selection policy.
	[[nodiscard]] PresenterArbiter& Arbiter() { return arbiter_; }
	/// Counter snapshot.
	[[nodiscard]] FrameChannelStats Stats() const;

	[[nodiscard]] ipc::ChannelKind Kind() const override { return ipc::ChannelKind::Frame; }
	void OnConnected(const ipc::ConnectionInfo& connection) override;
	[[nodiscard]] bool OnPacket(const ipc::ConnectionInfo& connection, const ipc::PacketHeader& header,
								ipc::PacketReader& reader) override;
	void OnDropped(const ipc::ConnectionInfo& connection, const ipc::DroppedReport& report) override;
	void OnDisconnected(const ipc::ConnectionInfo& connection) override;

	/// Typed record handlers (the dispatcher calls these; tests may too).
	void HandleContextObserved(const ipc::ConnectionInfo& connection, const ContextObserved& context);
	void HandleSurfaceObserved(const ipc::ConnectionInfo& connection, const SurfaceObserved& surface);
	void HandleSurfaceDestroyed(const ipc::ConnectionInfo& connection, const SurfaceDestroyed& surface);
	void HandlePresentObserved(const ipc::ConnectionInfo& connection, const PresentObserved& present);

	[[nodiscard]] std::optional<int> LockedPresenterPid() const override;
	void SetLockedPidHandler(std::function<void(int)> handler) override;
	void SetPresentHandler(std::function<void(const PresentSample&)> handler) override;
	/// Dispatcher for the Frame record types beyond present (providers register their own handlers on it).
	[[nodiscard]] ipc::RawEventDispatcher* FrameEvents() override { return &dispatcher_; }
private:
	/// Per-pid entry for `pid` (created on first sight while the table has room); caller holds `statsMutex_`.
	[[nodiscard]] FramePidStats* PidEntry_(uint32_t pid);

	/// Decoder table for the Frame message types.
	ipc::RawEventDispatcher dispatcher_;
	/// Presenter selection.
	PresenterArbiter arbiter_;
	/// See FrameChannelStats::testStallMs.
	const int testStallMs_;
	/// Guards `presentHandler_`.
	mutable std::mutex handlerMutex_;
	/// Measurement ingest (present provider).
	std::function<void(const PresentSample&)> presentHandler_;
	/// Logs the first routed present once.
	std::atomic<bool> loggedFirstIngest_{false};
	/// Guards every counter below.
	mutable std::mutex statsMutex_;
	/// Counters (see FrameChannelStats).
	FrameChannelStats stats_{};
};
} // namespace pmon::lin::msr::present
