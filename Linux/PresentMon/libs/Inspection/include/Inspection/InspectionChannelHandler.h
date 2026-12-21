// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Ipc/RecorderReactor.h>
#include <Ipc/Inspection.h>
#include <Ipc/OwnedFd.h>

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace pmon::lin::insp {
/// Every inspection section, in report order.
inline constexpr std::array kInspectSections{
	ipc::InspectSection::UiTree,		 ipc::InspectSection::Metrics,		   ipc::InspectSection::SurfaceSwapchain,
	ipc::InspectSection::SurfaceOverlay, ipc::InspectSection::SurfaceComposed,
};

/// Outcome of one requested section.
struct SectionResult
{
	/// Section the result answers.
	ipc::InspectSection section = ipc::InspectSection::UiTree;
	/// True when the section was captured.
	bool ok = false;
	/// Why it is not available (empty when `ok`).
	std::string reason{};
	/// Text sections: the JSON body.
	std::string body{};
	/// UI store generation the section reflects (0 when not applicable).
	uint64_t generation = 0;
	/// Surface sections: written PNG, extent, source layout, and (overlay) whether anything was drawn.
	std::filesystem::path file{};
	uint32_t width = 0;
	uint32_t height = 0;
	ipc::PixelLayout layout = ipc::PixelLayout::Bgra8;
	bool augmented = false;
};

/// Everything one inspection request produced.
struct InspectionResult
{
	/// Recorder request id.
	uint64_t requestId = 0;
	/// Inspection connections of the pid the request was posted to.
	std::size_t postedTo = 0;
	/// True once a injected framework armed the request; `surface` / `serial` / `armedNs` are the armed present.
	bool armed = false;
	uint64_t surface = 0;
	uint64_t serial = 0;
	int64_t armedNs = 0;
	/// UI store generation of the overlay frame drawn for the armed present (from its UI tree), when one arrived.
	std::optional<uint64_t> generation = std::nullopt;
	/// One entry per requested section, in InspectSection bit order.
	std::vector<SectionResult> sections{};
};

/// Inspection channel counters (recorder lifetime).
struct InspectionChannelStats
{
	/// Inspection connections accepted, and the ones open now.
	uint64_t connections = 0;
	uint64_t openConnections = 0;
	/// Requests posted, and the ones some injected framework armed.
	uint64_t requests = 0;
	uint64_t armed = 0;
	/// Parts and surfaces received for the outstanding request, and records ignored (stale or foreign).
	uint64_t parts = 0;
	uint64_t surfaces = 0;
	uint64_t ignored = 0;
};

/** Recorder side of the Inspection channel. Inspect posts one request to every Inspection connection of a pid; the
 * first injected framework that arms it at a present owns the answer, whose parts and surface descriptors the reactor
 * delivers on its I/O thread. Inspect waits for every requested section, then (on the caller's thread, off the I/O
 * thread) maps each surface memfd, converts it to RGBA8, and writes it as PNG. One request is outstanding at a time;
 * concurrent Inspect calls run one after another. */
class InspectionChannelHandler final : public ipc::IChannelHandler
{
public:
	/// Posts through `reactor` (which must also route this handler).
	explicit InspectionChannelHandler(ipc::RecorderReactor& reactor);

	/** Requests `sections` (ipc::InspectSection bits) from `pid` at its next present and waits up to `timeout`
	 * for the answers; surfaces are written as `<filePrefix><token>.png` into `artifactDir` (which must exist).
	 * Sections that did not arrive in time are reported unavailable. Blocks: never call it on the reactor I/O thread.
	 */
	[[nodiscard]] InspectionResult Inspect(uint32_t pid, uint32_t sections, const std::filesystem::path& artifactDir,
										   std::chrono::milliseconds timeout, const std::string& filePrefix = {});
	/// Pids with an open Inspection connection, in no particular order.
	[[nodiscard]] std::vector<uint32_t> GetConnectedPids() const;
	/// Counter snapshot.
	[[nodiscard]] InspectionChannelStats Stats() const;

	[[nodiscard]] ipc::ChannelKind Kind() const override { return ipc::ChannelKind::Inspection; }
	void OnConnected(const ipc::ConnectionInfo& connection) override;
	/// Accepts InspectArmed and InspectPart; every other record is unknown.
	[[nodiscard]] bool OnPacket(const ipc::ConnectionInfo& connection, const ipc::PacketHeader& header,
								ipc::PacketReader& reader) override;
	/// Accepts InspectSurface with its memfd; every other record is unknown.
	[[nodiscard]] bool OnPacketWithFd(const ipc::ConnectionInfo& connection, const ipc::PacketHeader& header,
									  ipc::PacketReader& reader, ipc::OwnedFd fd) override;
	void OnDisconnected(const ipc::ConnectionInfo& connection) override;
private:
	/// One received surface and its descriptor.
	struct ReceivedSurface_
	{
		/// Surface header.
		ipc::InspectSurface header{};
		/// Pixels (sealed memfd).
		ipc::OwnedFd fd{};
	};
	/// State of the outstanding request; guarded by `mutex_`.
	struct Outstanding_
	{
		/// Request id (0: none outstanding).
		uint64_t requestId = 0;
		/// Requested section bits, the requested ones answered so far, and every section received (duplicates are
		/// ignored).
		uint32_t sections = 0;
		uint32_t answered = 0;
		uint32_t received = 0;
		/// Connections the request was posted to (only they may arm it); disconnected ones are removed.
		std::vector<uint64_t> targets{};
		/// The arming connection, or every target, disconnected: the request ends early.
		bool lost = false;
		/// Armed present and the connection that armed it.
		std::optional<ipc::InspectArmed> armed = std::nullopt;
		uint64_t connectionId = 0;
		/// Received text parts (including unrequested UI trees) and surfaces.
		std::vector<ipc::InspectPart> parts{};
		std::vector<ReceivedSurface_> surfaces{};
	};

	/// True when `requestId` / `connectionId` belong to the armed outstanding request. Caller holds `mutex_`.
	[[nodiscard]] bool AcceptAnswer_(uint64_t requestId, uint64_t connectionId) const;

	/// Send path.
	ipc::RecorderReactor& reactor_;
	/// Serializes Inspect.
	std::mutex inspectMutex_;
	/// Guards everything below.
	mutable std::mutex mutex_;
	/// Signaled when the outstanding request makes progress.
	std::condition_variable progress_;
	/// Open Inspection connections: connection id -> pid.
	std::unordered_map<uint64_t, uint32_t> pidByConnection_;
	/// Outstanding request.
	Outstanding_ outstanding_{};
	/// Last request id handed out.
	uint64_t lastRequestId_ = 0;
	/// Counters.
	InspectionChannelStats stats_{};
};
} // namespace pmon::lin::insp
