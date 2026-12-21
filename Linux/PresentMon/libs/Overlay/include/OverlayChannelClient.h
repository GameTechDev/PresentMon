// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <OverlayProto.h>
#include <SeriesStore.h>

#include <InjectedFramework/ModuleServices.h>

#include <cstdint>
#include <mutex>

namespace pmon::lin::ovl {
/// Connection lifecycle of the injected framework-side overlay channel.
enum class OverlayChannelStatus
{
	/// IPC not configured (overlay runs standalone: frametime only).
	Disabled,
	/// Configured; connecting or waiting for Welcome.
	Pending,
	/// Welcome accepted.
	Connected,
	/// Connect failed or the recorder rejected the channel; not retried in this process image.
	Failed,
	/// Recorder closed the connection; not retried in this process image.
	Closed,
};

/// Latest state received from the recorder.
struct OverlayChannelState
{
	/// Connection status after the most recent drain.
	OverlayChannelStatus status = OverlayChannelStatus::Disabled;
	/// Transport state behind `status` (for logs).
	ipc::ClientChannelState transport = ipc::ClientChannelState::Disabled;
	/// True while the recorder has selected this process as its locked presenter (cleared when the channel goes down).
	bool isPresenter = false;
	/// Panel visibility from the most recent Control record (visible until told otherwise).
	bool visible = true;
	/// Control records consumed (kept across a fork reset, so applied counts stay comparable).
	uint64_t controlCount = 0;
	/// Times this client restarted in a forked child (state except the record counts is reset and the child
	/// connects as itself).
	uint32_t forkResets = 0;
};

/** injected framework-side overlay channel endpoint over the module's Overlay control channel. Record handlers on the runtime's
 * I/O thread keep the newest Control record in an inbox and write Series records straight into the SeriesStore;
 * DrainLatest connects on first use (and after a fork) and copies whatever is newer than what it consumed last. Never
 * blocks and never logs (the overlay session owns logging). In a forked child the first drain discards the inherited
 * state except the record counts. Not thread-safe for DrainLatest; the overlay session serializes it. Handlers may run
 * on the I/O thread concurrently with DrainLatest and take the inbox mutex briefly. */
class OverlayChannelClient
{
public:
	/// Registers the overlay record handlers on `channel` (must precede any use of the channel); Series records
	/// are applied to `series`, which must outlive the client. An unconfigured channel yields a permanently
	/// Disabled client.
	OverlayChannelClient(ifr::ControlChannel channel, SeriesStore& series);

	/// Connects when idle (call at install so the I/O thread exists before the first present).
	void Connect();
	/// Connects on first use, consumes new recorder records, and returns the latest state.
	const OverlayChannelState& DrainLatest();
private:
	/// Newest-only inbox written by an I/O-thread handler and read by DrainLatest.
	struct ControlInbox_
	{
		/// Guards value and count.
		std::mutex mutex;
		/// Newest payload; meaningful when count > 0.
		OverlayControl value{};
		/// Increments on every handler store (monotonic across forks for consumer comparison).
		uint64_t count = 0;
	};

	/// Copies a newer Control inbox into `state_`.
	void ReadControl_();

	/// Overlay control channel.
	ifr::ControlChannel channel_;
	/// Receives Series records.
	SeriesStore& series_;
	/// Control inbox (I/O thread writes; DrainLatest reads).
	ControlInbox_ controlInbox_{};
	/// Last controlCount copied into `state_`.
	uint64_t seenControl_ = 0;
	/// Fork generation this client's state belongs to.
	uint32_t generation_ = 0;
	/// State returned by DrainLatest.
	OverlayChannelState state_{};
};
} // namespace pmon::lin::ovl
