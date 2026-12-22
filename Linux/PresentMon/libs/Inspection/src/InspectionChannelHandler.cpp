// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Inspection/InspectionChannelHandler.h>

#include <Inspection/SurfaceImage.h>

#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <bit>
#include <exception>
#include <format>
#include <ranges>
#include <utility>

namespace pmon::lin::insp {
namespace {
/// Largest surface width or height accepted from a graphics runtime.
constexpr uint32_t kMaxSurfaceExtent_ = 16384;
/// Largest surface memfd accepted from a graphics runtime.
constexpr uint64_t kMaxSurfaceBytes_ = 512ull << 20;

/// True when `section` names exactly one known section.
bool IsSection_(const ipc::InspectSection section)
{
	return std::ranges::find(kInspectSections, section) != kInspectSections.end();
}
} // namespace

InspectionChannelHandler::InspectionChannelHandler(ipc::RecorderReactor& reactor)
	: reactor_(reactor)
{}

InspectionResult InspectionChannelHandler::Inspect(const uint32_t pid, const uint32_t sections,
												   const std::filesystem::path& artifactDir,
												   const std::chrono::milliseconds timeout,
												   const std::string& filePrefix)
{
	const std::lock_guard inspectLock(inspectMutex_);
	std::unique_lock lock(mutex_);
	const uint64_t requestId = ++lastRequestId_;
	std::vector<uint64_t> targets;
	for (const auto& [connectionId, clientPid] : pidByConnection_) {
		if (clientPid == pid) {
			targets.push_back(connectionId);
		}
	}
	outstanding_ = Outstanding_{.requestId = requestId, .sections = sections, .targets = targets};
	++stats_.requests;
	lock.unlock();

	const ipc::InspectRequest request{.requestId = requestId, .sections = sections};
	std::size_t posted = 0;
	for (const uint64_t connectionId : targets) {
		if (reactor_.PostQueued(connectionId,
								ipc::MakePacketEncoder(ipc::ChannelKind::Inspection, ipc::kInspectRequest, request))) {
			++posted;
		} else {
			spdlog::warn("inspection channel: PostQueued failed for request {} connection {}", requestId, connectionId);
		}
	}
	spdlog::info("inspection channel: request {} (sections 0x{:x}) posted to {}/{} connection(s) of pid {}", requestId,
				 sections, posted, targets.size(), pid);

	// Nothing to wait for when no request reached a connection; the answer can only come from a posted request.
	lock.lock();
	if (posted > 0) {
		(void)progress_.wait_for(lock, timeout, [&] {
			return outstanding_.lost ||
				   (outstanding_.armed.has_value() && (outstanding_.answered & sections) == sections);
		});
	}
	Outstanding_ done = std::exchange(outstanding_, Outstanding_{});
	lock.unlock();

	InspectionResult result{.requestId = requestId, .postedTo = posted, .armed = done.armed.has_value()};
	if (done.armed) {
		result.surface = done.armed->surface;
		result.serial = done.armed->serial;
		result.armedNs = done.armed->armedNs;
	}
	for (const ipc::InspectPart& part : done.parts) {
		if (part.section == ipc::InspectSection::UiTree && part.status == ipc::InspectStatus::Ok) {
			result.generation = part.generation;
		}
	}
	const std::string missing = targets.empty() ? "the process has no inspection connection"
								: posted == 0	? "the request could not be posted to the process"
								: done.lost		? "the graphics runtime disconnected before answering"
								: !done.armed	? "no present armed the request before the timeout"
												: "no answer before the timeout";
	for (const ipc::InspectSection section : kInspectSections) {
		if ((sections & (uint32_t)section) == 0) {
			continue;
		}
		SectionResult& entry = result.sections.emplace_back(SectionResult{.section = section, .reason = missing});
		const auto partIt =
			std::ranges::find_if(done.parts, [&](const ipc::InspectPart& part) { return part.section == section; });
		if (partIt != done.parts.end()) {
			entry.ok = partIt->status == ipc::InspectStatus::Ok;
			entry.reason = entry.ok ? std::string{} : partIt->body.value;
			entry.body = entry.ok ? partIt->body.value : std::string{};
			entry.generation = partIt->generation;
			continue;
		}
		const auto surfaceIt = std::ranges::find_if(
			done.surfaces, [&](const ReceivedSurface_& surface) { return surface.header.section == section; });
		if (surfaceIt == done.surfaces.end()) {
			continue;
		}
		const ipc::InspectSurface& header = surfaceIt->header;
		try {
			const std::vector<std::byte> texels = ReadSealedMemfd(surfaceIt->fd.Get(), header.bytes);
			const RgbaImage image = ConvertToRgba8(texels, header.layout, header.width, header.height, header.rowPitch,
												   section != ipc::InspectSection::SurfaceOverlay);
			entry.file = artifactDir / (filePrefix + ipc::InspectSectionToken(section) + ".png");
			WritePng(image, entry.file);
			entry.ok = true;
			entry.reason.clear();
			entry.generation = result.generation.value_or(0);
			entry.width = header.width;
			entry.height = header.height;
			entry.layout = header.layout;
			entry.augmented = header.augmented != 0;
		} catch (const std::exception& e) {
			entry.reason = e.what();
		}
	}
	spdlog::info("inspection channel: request {} {} (surface {}, serial {}); {}/{} section(s) ok", requestId,
				 result.armed ? "armed" : "not armed", result.surface, result.serial,
				 std::ranges::count_if(result.sections, &SectionResult::ok), result.sections.size());
	return result;
}

std::vector<uint32_t> InspectionChannelHandler::GetConnectedPids() const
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

InspectionChannelStats InspectionChannelHandler::Stats() const
{
	const std::lock_guard lock(mutex_);
	return stats_;
}

void InspectionChannelHandler::OnConnected(const ipc::ConnectionInfo& connection)
{
	{
		const std::lock_guard lock(mutex_);
		pidByConnection_[connection.connectionId] = connection.pid;
		++stats_.connections;
		++stats_.openConnections;
	}
	spdlog::info("inspection channel: layer client connected pid={}", connection.pid);
}

bool InspectionChannelHandler::AcceptAnswer_(const uint64_t requestId, const uint64_t connectionId) const
{
	return requestId != 0 && requestId == outstanding_.requestId && outstanding_.armed &&
		   connectionId == outstanding_.connectionId;
}

bool InspectionChannelHandler::OnPacket(const ipc::ConnectionInfo& connection, const ipc::PacketHeader& header,
										ipc::PacketReader& reader)
{
	if (header.messageType == ipc::kInspectArmed) {
		const ipc::InspectArmed armed = reader.Read<ipc::InspectArmed>();
		{
			const std::lock_guard lock(mutex_);
			if (armed.requestId == 0 || armed.requestId != outstanding_.requestId || outstanding_.armed ||
				std::ranges::find(outstanding_.targets, connection.connectionId) == outstanding_.targets.end()) {
				++stats_.ignored;
				return true;
			}
			outstanding_.armed = armed;
			outstanding_.connectionId = connection.connectionId;
			++stats_.armed;
		}
		progress_.notify_all();
		return true;
	}
	if (header.messageType != ipc::kInspectPart) {
		return false;
	}
	ipc::InspectPart part = reader.Read<ipc::InspectPart>();
	{
		const std::lock_guard lock(mutex_);
		const uint32_t bit = (uint32_t)part.section;
		const bool requested = (outstanding_.sections & bit) != 0;
		// Unrequested UI trees are kept (they name the generation the surfaces show); surfaces only come as pixels.
		if (!AcceptAnswer_(part.requestId, connection.connectionId) || !IsSection_(part.section) ||
			(outstanding_.received & bit) != 0 || (!requested && part.section != ipc::InspectSection::UiTree) ||
			((bit & ipc::kInspectSurfaceSections) != 0 && part.status == ipc::InspectStatus::Ok)) {
			++stats_.ignored;
			return true;
		}
		outstanding_.received |= bit;
		if (requested) {
			outstanding_.answered |= bit;
		}
		outstanding_.parts.push_back(std::move(part));
		++stats_.parts;
	}
	progress_.notify_all();
	return true;
}

bool InspectionChannelHandler::OnPacketWithFd(const ipc::ConnectionInfo& connection, const ipc::PacketHeader& header,
											  ipc::PacketReader& reader, ipc::OwnedFd fd)
{
	if (header.messageType != ipc::kInspectSurface) {
		return false;
	}
	const ipc::InspectSurface surface = reader.Read<ipc::InspectSurface>();
	{
		const std::lock_guard lock(mutex_);
		const uint32_t bit = (uint32_t)surface.section;
		if (!AcceptAnswer_(surface.requestId, connection.connectionId) ||
			(bit & ipc::kInspectSurfaceSections & outstanding_.sections) == 0 || !std::has_single_bit(bit) ||
			(outstanding_.received & bit) != 0) {
			++stats_.ignored;
			return true;
		}
		outstanding_.received |= bit;
		outstanding_.answered |= bit;
		// The header sizes every recorder allocation (and stb's int arithmetic): bound it before Inspect maps anything.
		const uint64_t rowBytes = (uint64_t)surface.width * 4;
		std::string invalid;
		if (surface.width == 0 || surface.height == 0 || surface.width > kMaxSurfaceExtent_ ||
			surface.height > kMaxSurfaceExtent_) {
			invalid =
				std::format("surface extent {}x{} is outside 1..{}", surface.width, surface.height, kMaxSurfaceExtent_);
		} else if (surface.rowPitch < rowBytes || surface.bytes != (uint64_t)surface.rowPitch * surface.height ||
				   surface.bytes > kMaxSurfaceBytes_) {
			invalid = std::format("surface row pitch {} / size {} do not fit {}x{} (at most {} bytes)",
								  surface.rowPitch, surface.bytes, surface.width, surface.height, kMaxSurfaceBytes_);
		} else if (surface.layout < ipc::PixelLayout::Bgra8 || surface.layout > ipc::PixelLayout::Bgr10A2) {
			invalid = std::format("unknown pixel layout {}", (int)surface.layout);
		}
		if (invalid.empty()) {
			outstanding_.surfaces.push_back(ReceivedSurface_{.header = surface, .fd = std::move(fd)});
			++stats_.surfaces;
		} else {
			++stats_.ignored;
			outstanding_.parts.push_back(ipc::InspectPart{
				.requestId = surface.requestId,
				.section = surface.section,
				.status = ipc::InspectStatus::Unavailable,
				.surface = surface.surface,
				.serial = surface.serial,
				.body = ipc::LongText{.value = "invalid surface record: " + invalid},
			});
		}
	}
	progress_.notify_all();
	return true;
}

void InspectionChannelHandler::OnDisconnected(const ipc::ConnectionInfo& connection)
{
	{
		const std::lock_guard lock(mutex_);
		if (pidByConnection_.erase(connection.connectionId) > 0) {
			--stats_.openConnections;
		}
		// The request cannot complete once the connection that armed it, or every connection it went to, is gone.
		std::erase(outstanding_.targets, connection.connectionId);
		if (outstanding_.requestId != 0 && (outstanding_.armed ? connection.connectionId == outstanding_.connectionId
															   : outstanding_.targets.empty())) {
			outstanding_.lost = true;
		}
	}
	progress_.notify_all();
	spdlog::debug("inspection channel: connection={} pid={} disconnected", connection.connectionId, connection.pid);
}
} // namespace pmon::lin::insp
