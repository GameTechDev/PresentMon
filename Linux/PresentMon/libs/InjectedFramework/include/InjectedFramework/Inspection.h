// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <InjectedFramework/Identity.h>

#include <Ipc/ClientRuntime.h>
#include <Ipc/Inspection.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>

namespace pmon::lin::ifr {
/// One surface is about to be presented: reported before any present-stage work of the API core, so inspection
/// requests arm at one present that every component then answers for.
struct PresentStarting
{
	/// Surface being presented.
	SurfaceId surface = 0;
	/// 1-based present serial of the surface.
	uint64_t serial = 0;
	/// CLOCK_MONOTONIC ns when the core intercepted the present.
	int64_t startNs = 0;
};

/// One recorder inspection request armed at one present.
struct ArmedInspection
{
	/// Recorder request id (echoed in every answer).
	uint64_t requestId = 0;
	/// ipc::InspectSection bits.
	uint32_t sections = 0;
	/// Surface of the present the request was armed at.
	SurfaceId surface = 0;
	/// Serial of that present.
	uint64_t serial = 0;

	/// True when `section` was requested.
	[[nodiscard]] bool Wants(ipc::InspectSection section) const { return (sections & (uint32_t)section) != 0; }
};

/** Present-correlated inspection of the process runtime, over the Inspection channel. The recorder posts one request
 * at a time; a record handler stores the newest request, and the runtime arms it at the next present it starts
 * (OnPresentStarting, before any present-stage work) and reports InspectArmed. Modules then ask ArmedAt with the
 * surface and serial they work on, so every module answers for the same present without knowing about the others;
 * answers go back through SendPart and SendSurface.
 *
 * Disabled (every call a no-op) unless the inspection module is present and a recorder socket is configured.
 * Thread-safe and non-blocking: presents on different threads may start concurrently. */
class InspectionPort
{
public:
	/// Port over `transport` (which must outlive it); registers the request handler when `enabled`. `composedOnly`
	/// names the composed-only module: the presenter then answers the composed image alone.
	InspectionPort(ipc::ClientRuntime& transport, bool enabled, bool composedOnly = false);

	/// True when the runtime answers inspection requests in this process.
	[[nodiscard]] bool Enabled() const { return enabled_; }
	/// True when inspection serves only the composed image (no target stage), so requests arm and capture at Composed.
	[[nodiscard]] bool ComposedOnly() const { return composedOnly_; }
	/// Arms a newly arrived request at this present and reports it to the recorder.
	void OnPresentStarting(const PresentStarting& present);
	/// The request armed at exactly `surface` / `serial`, if any (one atomic load when nothing is armed).
	[[nodiscard]] std::optional<ArmedInspection> ArmedAt(SurfaceId surface, uint64_t serial) const;
	/// Sends one text section, or the reason `section` is unavailable, for `armed`. A body over
	/// ipc::kLongTextMaxBytes is sent as unavailable with its size.
	void SendPart(const ArmedInspection& armed, ipc::InspectSection section, ipc::InspectStatus status,
				  uint64_t generation, std::string body);
	/// Sends one surface header with `fd` (the caller keeps and closes its descriptor).
	ipc::EmitResult SendSurface(const ipc::InspectSurface& surface, int fd);
private:
	/// Newest InspectRequest stored by the I/O-thread handler; empty when `sequence` is 0.
	struct PendingRequest_
	{
		/// Recorder request payload.
		ipc::InspectRequest request{};
		/// Monotonic id from `nextSequence_` when the handler stored this request (0 = empty). Cleared on claim;
		/// `nextSequence_` itself is not, so the next store gets a fresh id above `consumedSequence_`.
		uint64_t sequence = 0;
	};

	/// Process transport.
	ipc::ClientRuntime& transport_;
	/// See Enabled.
	const bool enabled_;
	/// See ComposedOnly.
	const bool composedOnly_;
	/// Serial of the newest armed present (0 before the first); checked before taking `mutex_`, so only that
	/// present's lookups lock.
	std::atomic<uint64_t> armedSerial_{0};
	/// Sequence of the newest request already taken (armed or discarded).
	std::atomic<uint64_t> consumedSequence_{0};
	/// Guards `armed_`, `pending_`, and `nextSequence_`. Never held while sending; a present without a new request
	/// never takes it except to claim `pending_`.
	mutable std::mutex mutex_;
	/// Most recently armed request.
	ArmedInspection armed_{};
	/// Newest request from the recorder, overwritten by the record handler.
	PendingRequest_ pending_{};
	/// Next sequence number to assign (increments only; reset on fork with `consumedSequence_`).
	uint64_t nextSequence_ = 0;
	/// Fork generation of the pending/armed state (cleared when a forked child first presents).
	uint32_t forkGeneration_ = 0;
};
} // namespace pmon::lin::ifr
