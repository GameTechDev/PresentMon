// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "OverlayChannelHandler.h"

#include <spdlog/spdlog.h>

#include <ranges>
#include <utility>

namespace pmon::lin::ovl {
OverlayChannelHandler::OverlayChannelHandler(ipc::RecorderReactor& reactor)
	: reactor_(reactor)
{}

bool OverlayChannelHandler::PostControl_(const uint64_t connectionId, const bool isPresenter)
{
	const bool posted =
		reactor_.PostQueued(connectionId, ipc::MakePacketEncoder(ipc::ChannelKind::Overlay, kOverlayControl,
																 OverlayControl{
																	 .isPresenter = (uint8_t)(isPresenter ? 1 : 0),
																	 .visible = (uint8_t)(stats_.visible ? 1 : 0),
																 }));
	if (posted) {
		++stats_.controlPosted;
	} else {
		++stats_.postFailures;
	}
	return posted;
}

void OverlayChannelHandler::SetPresenterPid(const uint32_t pid)
{
	std::vector<uint64_t> newlyTargeted;
	uint32_t previous = 0;
	FullStateFn fullState;
	{
		const std::lock_guard lock(mutex_);
		if (stats_.presenterPid == pid) {
			return;
		}
		previous = stats_.presenterPid;
		stats_.presenterPid = pid;
		newest_.clear();
		fullState = fullState_;
		// The previous presenter stops drawing; connections that connected before the lock start. A refused demotion
		// is kept pending and retried on later series posts, since the connection still believes it presents.
		for (const auto& [connectionId, clientPid] : pidByConnection_) {
			if (previous != 0 && clientPid == previous) {
				if (!PostControl_(connectionId, false)) {
					pendingDemotions_.insert(connectionId);
				}
			} else if (pid != 0 && clientPid == pid) {
				// Locking the connection again supersedes any demotion still waiting to be delivered.
				pendingDemotions_.erase(connectionId);
				newlyTargeted.push_back(connectionId);
			}
		}
	}
	for (const uint64_t connectionId : newlyTargeted) {
		if (fullState) {
			fullState(connectionId);
		} else {
			(void)PostControlTo(connectionId);
		}
	}
	spdlog::info("overlay channel: locked presenter pid={} (previous {}; {} connection(s) already open)", pid, previous,
				 newlyTargeted.size());
}

void OverlayChannelHandler::SetFullStateCallback(FullStateFn callback)
{
	const std::lock_guard lock(mutex_);
	fullState_ = std::move(callback);
}

std::vector<uint64_t> OverlayChannelHandler::PresenterConnections() const
{
	const std::lock_guard lock(mutex_);
	std::vector<uint64_t> ids;
	if (stats_.presenterPid == 0) {
		return ids;
	}
	for (const auto& [connectionId, clientPid] : pidByConnection_) {
		if (clientPid == stats_.presenterPid) {
			ids.push_back(connectionId);
		}
	}
	return ids;
}

bool OverlayChannelHandler::PostControlTo(const uint64_t connectionId)
{
	const std::lock_guard lock(mutex_);
	const bool posted = reactor_.PostQueued(
		connectionId,
		ipc::MakePacketEncoder(ipc::ChannelKind::Overlay, kOverlayControl,
							   OverlayControl{.isPresenter = 1, .visible = (uint8_t)(stats_.visible ? 1 : 0)}));
	if (posted) {
		++stats_.controlPosted;
	} else {
		++stats_.postFailures;
	}
	return posted;
}

bool OverlayChannelHandler::PostSchemaTo(const uint64_t connectionId, const SeriesSchema& schema)
{
	return reactor_.PostQueued(connectionId,
							   ipc::MakePacketEncoder(ipc::ChannelKind::Overlay, kOverlaySeriesSchema, schema));
}

bool OverlayChannelHandler::PostClearTo(const uint64_t connectionId, const SeriesClear& clear)
{
	return reactor_.PostQueued(connectionId,
							   ipc::MakePacketEncoder(ipc::ChannelKind::Overlay, kOverlaySeriesClear, clear));
}

bool OverlayChannelHandler::PostSeriesPoints(const SeriesPoints& points)
{
	const std::lock_guard lock(mutex_);
	// Every publish tick retries the demotions the reactor refused, so a full queue delays the stop without losing it.
	for (auto it = pendingDemotions_.begin(); it != pendingDemotions_.end();) {
		if (PostControl_(*it, false)) {
			it = pendingDemotions_.erase(it);
		} else {
			++it;
		}
	}
	if (stats_.presenterPid == 0) {
		return true;
	}
	bool allPosted = true;
	std::size_t delivered = 0;
	for (const auto& [connectionId, clientPid] : pidByConnection_) {
		if (clientPid != stats_.presenterPid) {
			continue;
		}
		if (reactor_.PostQueued(connectionId,
								ipc::MakePacketEncoder(ipc::ChannelKind::Overlay, kOverlaySeriesPoints, points))) {
			stats_.pointsPosted += points.points.Size();
			++delivered;
		} else {
			++stats_.postFailures;
			allPosted = false;
		}
	}
	if (delivered > 0) {
		for (const SeriesPoint& point : points.points.Items()) {
			newest_[point.seriesId] = SeriesNewest{.seriesId = point.seriesId,
												   .timestampNs = point.timestampNs,
												   .tag = point.tag,
												   .payload = point.payload};
		}
		if (!loggedFirstPoints_.exchange(true)) {
			spdlog::info("overlay channel: first series points delivered to pid={} ({} point(s))", stats_.presenterPid,
						 points.points.Size());
		}
	}
	return allPosted;
}

bool OverlayChannelHandler::PostSeriesClear(const SeriesClear& clear)
{
	const std::lock_guard lock(mutex_);
	if (stats_.presenterPid == 0) {
		return true;
	}
	bool allPosted = true;
	for (const auto& [connectionId, clientPid] : pidByConnection_) {
		if (clientPid != stats_.presenterPid) {
			continue;
		}
		if (!reactor_.PostQueued(connectionId,
								 ipc::MakePacketEncoder(ipc::ChannelKind::Overlay, kOverlaySeriesClear, clear))) {
			++stats_.postFailures;
			allPosted = false;
		}
	}
	return allPosted;
}

void OverlayChannelHandler::NoteResync()
{
	const std::lock_guard lock(mutex_);
	++stats_.resyncs;
}

void OverlayChannelHandler::SetVisible(const bool visible)
{
	const std::lock_guard lock(mutex_);
	stats_.visible = visible;
	for (const auto& [connectionId, clientPid] : pidByConnection_) {
		if (stats_.presenterPid != 0 && clientPid == stats_.presenterPid) {
			PostControl_(connectionId, true);
		}
	}
}

std::vector<uint32_t> OverlayChannelHandler::GetConnectedPids() const
{
	const std::lock_guard lock(mutex_);
	// A plain loop: clang with libstdc++ 14 cannot compile std::ranges::to here (forward_like is used before its
	// deduced return type is defined).
	std::vector<uint32_t> pids;
	pids.reserve(pidByConnection_.size());
	for (const auto& entry : pidByConnection_) {
		pids.push_back(entry.second);
	}
	return pids;
}

OverlayChannelStats OverlayChannelHandler::Stats() const
{
	const std::lock_guard lock(mutex_);
	OverlayChannelStats stats = stats_;
	for (const auto& entry : newest_) {
		stats.newest.push_back(entry.second);
	}
	return stats;
}

void OverlayChannelHandler::OnConnected(const ipc::ConnectionInfo& connection)
{
	bool isPresenter = false;
	FullStateFn fullState;
	{
		const std::lock_guard lock(mutex_);
		pidByConnection_[connection.connectionId] = connection.pid;
		++stats_.connections;
		++stats_.openConnections;
		isPresenter = connection.pid != 0 && connection.pid == stats_.presenterPid;
		fullState = fullState_;
	}
	if (isPresenter) {
		if (fullState) {
			fullState(connection.connectionId);
		} else {
			(void)PostControlTo(connection.connectionId);
		}
	}
	spdlog::info("overlay channel: framework client connected pid={}{}", connection.pid,
				 isPresenter ? " (presentert)" : "");
}

bool OverlayChannelHandler::OnPacket(const ipc::ConnectionInfo&, const ipc::PacketHeader&, ipc::PacketReader&)
{
	return false;
}

void OverlayChannelHandler::OnDisconnected(const ipc::ConnectionInfo& connection)
{
	{
		const std::lock_guard lock(mutex_);
		if (pidByConnection_.erase(connection.connectionId) > 0) {
			--stats_.openConnections;
		}
		// A closed connection cannot receive the demotion any more.
		pendingDemotions_.erase(connection.connectionId);
	}
	spdlog::debug("overlay channel: client connection={} pid={} disconnected", connection.connectionId, connection.pid);
}
} // namespace pmon::lin::ovl
