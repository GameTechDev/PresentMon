// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include "RemotePolicy.h"

#include <Inspection/InspectionChannelHandler.h>
#include <Measurement/Present/FrameChannelHandler.h>
#include <OverlayRecorder.h>

#include <Ipc/RecorderReactor.h>

#include <memory>
#include <string>

namespace pmon::lin::ses {
class RemoteControlServer;

/** The capture session's IPC endpoint: one RecorderReactor listener with the Frame handler, plus the Overlay handler
 * when enabled and the Inspection handler when snapshots are enabled. Every graphics injection runtime in the session's
 * children connects here (PMON_IPC_SOCKET). */
class SessionIpcListener
{
public:
	/// Creates the stopped listener and its handlers.
	explicit SessionIpcListener(bool overlay);
	/// Stops the remote control server, then the reactor, before the handlers it routes to are destroyed.
	~SessionIpcListener();
	SessionIpcListener(const SessionIpcListener&) = delete;
	SessionIpcListener& operator=(const SessionIpcListener&) = delete;

	/// Adds the remote control server and Inspection channel; call before Start. `policy` decides which remote commands
	/// and inspection sections the capture serves.
	void EnableRemoteControl(RemotePolicy policy);
	/// Binds the listener (and the remote control listener) and starts the I/O threads; throws std::system_error on
	/// failure.
	void Start();
	/// Abstract socket spec for PMON_IPC_SOCKET (empty before Start).
	[[nodiscard]] std::string SocketSpec() const;

	/// Frame channel (present source and presenter arbiter).
	[[nodiscard]] msr::present::FrameChannelHandler& Frame() { return frame_; }
	[[nodiscard]] const msr::present::FrameChannelHandler& Frame() const { return frame_; }
	/// Overlay channel; null without --overlay.
	[[nodiscard]] ovl::OverlayRecorder* Overlay() { return overlay_.get(); }
	[[nodiscard]] const ovl::OverlayRecorder* Overlay() const { return overlay_.get(); }
	/// Listener and connection counters.
	[[nodiscard]] ipc::RecorderReactorSnapshot ReactorSnapshot() const { return reactor_.Snapshot(); }
	/// Restarts the backlog peaks for a new IPC health interval; counters are untouched.
	void ResetQueuedBytePeaks() { reactor_.ResetQueuedBytePeaks(); }
private:
	/// Shared listener (stopped explicitly first in the destructor).
	ipc::RecorderReactor reactor_;
	/// Frame channel handler (present source and presenter arbiter).
	msr::present::FrameChannelHandler frame_;
	/// Overlay channel handler; empty without --overlay.
	std::unique_ptr<ovl::OverlayRecorder> overlay_;
	/// Inspection channel handler; empty unless snapshots are enabled.
	std::unique_ptr<insp::InspectionChannelHandler> inspection_;
	/// Remote control server (destroyed first in the destructor); empty unless snapshots are enabled.
	std::unique_ptr<RemoteControlServer> remoteControl_;
};
} // namespace pmon::lin::ses
