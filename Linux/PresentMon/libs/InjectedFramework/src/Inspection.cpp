// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <InjectedFramework/Inspection.h>

#include <InjectedFramework/Log.h>

#include <Ipc/PacketCodec.h>

#include <CommonUtilities/log/LogLevel.h>
#include <CommonUtilities/sys/ForkGeneration.h>

#include <format>
#include <utility>
#include <vector>

namespace pmon::lin::ifr {
using namespace util;

namespace {
/// Encodes one Inspection channel record.
template <class T>
[[nodiscard]] std::vector<std::byte> Encode_(const uint16_t messageType, const T& payload)
{
	return ipc::EncodePacketToVector(
		ipc::PacketHeader{.channel = ipc::ChannelKind::Inspection, .messageType = messageType}, payload);
}
} // namespace

InspectionPort::InspectionPort(ipc::ClientRuntime& transport, const bool enabled, const bool composedOnly)
	: transport_(transport)
	, enabled_(enabled && transport.Configured())
	, composedOnly_(composedOnly)
	, forkGeneration_(sys::CurrentForkGeneration())
{
	if (!enabled_) {
		return;
	}
	// Newest-only: each recorder request overwrites the previous unread one. Sequence ids come from nextSequence_
	// so clearing pending_ after a claim cannot reuse a consumed id.
	transport_.SetRecordHandler(ipc::ChannelKind::Inspection, ipc::kInspectRequest,
								[this](const ipc::PacketHeader&, ipc::PacketReader& reader) {
									ipc::InspectRequest request = reader.Read<ipc::InspectRequest>();
									reader.ExpectEnd();
									const std::lock_guard lock(mutex_);
									pending_.request = request;
									pending_.sequence = ++nextSequence_;
								});
}

void InspectionPort::OnPresentStarting(const PresentStarting& present)
{
	if (!enabled_) {
		return;
	}
	transport_.Connect(ipc::ChannelKind::Inspection);

	// A forked child must not arm a request that arrived for the parent.
	if (const uint32_t generation = sys::CurrentForkGeneration(); generation != forkGeneration_) {
		const std::lock_guard lock(mutex_);
		forkGeneration_ = generation;
		pending_ = {};
		armed_ = {};
		nextSequence_ = 0;
		armedSerial_.store(0, std::memory_order_release);
		consumedSequence_.store(0, std::memory_order_release);
	}

	PendingRequest_ claimed{};
	{
		const std::lock_guard lock(mutex_);
		if (pending_.sequence == 0 || pending_.sequence <= consumedSequence_.load(std::memory_order_relaxed)) {
			return;
		}
		claimed = pending_;
		pending_ = {};
	}
	// A concurrent present on another thread may have taken the same sequence first.
	uint64_t seen = consumedSequence_.load(std::memory_order_acquire);
	while (seen < claimed.sequence && !consumedSequence_.compare_exchange_weak(seen, claimed.sequence)) {
	}
	if (seen >= claimed.sequence) {
		return;
	}

	{
		const std::lock_guard lock(mutex_);
		armed_ = ArmedInspection{
			.requestId = claimed.request.requestId,
			.sections = claimed.request.sections,
			.surface = present.surface,
			.serial = present.serial,
		};
		armedSerial_.store(present.serial, std::memory_order_release);
	}
	Log(log::Level::Info, "inspection: request {} armed at surface {} serial {} (sections 0x{:x})",
		claimed.request.requestId, present.surface, present.serial, claimed.request.sections);
	std::vector<std::byte> bytes = Encode_(ipc::kInspectArmed, ipc::InspectArmed{
																   .requestId = claimed.request.requestId,
																   .surface = present.surface,
																   .serial = present.serial,
																   .armedNs = present.startNs,
															   });
	(void)transport_.SendImmediate(ipc::ChannelKind::Inspection, ipc::kInspectArmed, bytes);
}

std::optional<ArmedInspection> InspectionPort::ArmedAt(const SurfaceId surface, const uint64_t serial) const
{
	if (!enabled_ || armedSerial_.load(std::memory_order_acquire) != serial) {
		return std::nullopt;
	}
	const std::lock_guard lock(mutex_);
	if (armed_.surface != surface || armed_.serial != serial) {
		return std::nullopt;
	}
	return armed_;
}

void InspectionPort::SendPart(const ArmedInspection& armed, const ipc::InspectSection section,
							  ipc::InspectStatus status, const uint64_t generation, std::string body)
{
	if (!enabled_) {
		return;
	}
	if (body.size() > ipc::kLongTextMaxBytes) {
		// A cut document is not valid JSON; say why the section is missing instead.
		body = std::format("{} section is {} bytes; limit {}", ipc::InspectSectionToken(section), body.size(),
						   ipc::kLongTextMaxBytes);
		status = ipc::InspectStatus::Unavailable;
		Log(log::Level::Warn, "inspection: request {}: {}", armed.requestId, body);
	}
	std::vector<std::byte> bytes = Encode_(ipc::kInspectPart, ipc::InspectPart{
																  .requestId = armed.requestId,
																  .section = section,
																  .status = status,
																  .surface = armed.surface,
																  .serial = armed.serial,
																  .generation = generation,
																  .body = ipc::LongText{std::move(body)},
															  });
	(void)transport_.SendImmediate(ipc::ChannelKind::Inspection, ipc::kInspectPart, bytes);
}

ipc::EmitResult InspectionPort::SendSurface(const ipc::InspectSurface& surface, const int fd)
{
	if (!enabled_) {
		return ipc::EmitResult::Unavailable;
	}
	std::vector<std::byte> bytes = Encode_(ipc::kInspectSurface, surface);
	return transport_.SendImmediateWithFd(ipc::ChannelKind::Inspection, ipc::kInspectSurface, bytes, fd);
}
} // namespace pmon::lin::ifr
