// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <OverlayRecorderTypes.h>

#include <Ipc/RecorderReactor.h>

#include <atomic>
#include <functional>
#include <cstdint>
#include <mutex>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace pmon::lin::ovl {
/** Recorder side of the Overlay channel: tracks each injected framework overlay connection's pid and pushes Control and
 * series records only to the target pid (the locked workload). Records go out through the reactor's ordered queue.
 * Thread-safe: the session sets the target and posts series records while the reactor reports
 * connections and records on its I/O thread. */
class OverlayChannelHandler final : public ipc::IChannelHandler
{
public:
	/// Posts through `reactor` (which must also route this handler).
	explicit OverlayChannelHandler(ipc::RecorderReactor& reactor);

	/// Selects the process that receives telemetry and draws the panel (0 clears); the previous target's
	/// connections are told to stop drawing.
	void SetPresenterPid(uint32_t pid);
	/// Called with a connection id when a connection becomes (or already is) the target's, to send it the full series
	/// state; invoked without the handler lock held, from the reactor thread or the caller of SetPresenterPid.
	using FullStateFn = std::function<void(uint64_t connectionId)>;
	/// Installs the full-state callback (call before traffic starts).
	void SetFullStateCallback(FullStateFn callback);
	/// Connection ids of the target pid (empty without a target).
	[[nodiscard]] std::vector<uint64_t> PresenterConnections() const;
	/// Posts Control (isPresenter, current visibility) to `connectionId`; false when the reactor refused it.
	bool PostControlTo(uint64_t connectionId);
	/// Posts `schema` to `connectionId`; false when the reactor refused it.
	bool PostSchemaTo(uint64_t connectionId, const SeriesSchema& schema);
	/// Posts `clear` to `connectionId`; false when the reactor refused it.
	bool PostClearTo(uint64_t connectionId, const SeriesClear& clear);
	/// Posts `points` to every target connection; false when any post was refused (counted as a failure). True
	/// without a target (nothing to deliver).
	bool PostSeriesPoints(const SeriesPoints& points);
	/// Posts `clear` to every target connection; false when any post was refused.
	bool PostSeriesClear(const SeriesClear& clear);
	/// Counts one completed resync.
	void NoteResync();
	/// Updates the panel visibility and posts it to the target.
	void SetVisible(bool visible);
	/// Pids of the open overlay connections, in no particular order.
	[[nodiscard]] std::vector<uint32_t> GetConnectedPids() const;
	/// Counter snapshot.
	[[nodiscard]] OverlayChannelStats Stats() const;

	[[nodiscard]] ipc::ChannelKind Kind() const override { return ipc::ChannelKind::Overlay; }
	/// Records the connection's pid; a target connection gets its Control state right away.
	void OnConnected(const ipc::ConnectionInfo& connection) override;
	/// The Overlay channel has no framework-to-recorder records.
	[[nodiscard]] bool OnPacket(const ipc::ConnectionInfo& connection, const ipc::PacketHeader& header,
								ipc::PacketReader& reader) override;
	void OnDisconnected(const ipc::ConnectionInfo& connection) override;
private:
	/// Posts Control (isPresenter, current visibility) to `connectionId`; false when the reactor refused it (counted as
	/// a post failure). Caller holds `mutex_`.
	bool PostControl_(uint64_t connectionId, bool isPresenter);

	/// Send path.
	ipc::RecorderReactor& reactor_;
	/// Guards everything below.
	mutable std::mutex mutex_;
	/// Open overlay connections: connection id -> pid.
	std::unordered_map<uint64_t, uint32_t> pidByConnection_;
	/// Connections that still have to receive isPresenter=false because the reactor refused the demotion; retried on
	/// each series post and dropped when the connection closes or is locked again.
	std::unordered_set<uint64_t> pendingDemotions_;
	/// Counters and the target/visibility state (see OverlayChannelStats).
	OverlayChannelStats stats_{};
	/// Logs the first delivered series points once.
	std::atomic<bool> loggedFirstPoints_{false};
	/// Full-state callback.
	FullStateFn fullState_;
	/// Newest point per series id; guarded by `mutex_`.
	std::map<uint16_t, SeriesNewest> newest_;
};
} // namespace pmon::lin::ovl
