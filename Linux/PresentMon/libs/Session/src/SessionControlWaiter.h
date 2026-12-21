// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <optional>

namespace pmon::lin::ses::cap {
enum class CaptureControlEvent
{
	None,
	Shutdown,
	TerminateWorkload,
	SegmentBoundary,
	SupervisorExit,
};

/// Main-thread wait set for capture session control signals (signals, timers, hotkeys).
class SessionControlWaiter
{
public:
	void SetSupervisorPid(pid_t pid);
	/// Exit code of the supervisor once it has exited; empty while it runs or when its status is unknown.
	[[nodiscard]] std::optional<int> SupervisorExitCode() const;

	void RequestShutdown();
	void RequestTerminateWorkload();
	void RequestSegmentBoundary();

	void ResetEpisodeFlags();

	[[nodiscard]] bool IsShutdownPending() const;

	/// Polls only child exit state without consuming queued capture-control events.
	[[nodiscard]] CaptureControlEvent PollSupervisorExit();
	[[nodiscard]] CaptureControlEvent WaitForEvent(std::chrono::milliseconds maxWait);
private:
	void NotifyAll() const;
	[[nodiscard]] CaptureControlEvent PollSupervisorExit_();

	mutable std::mutex mutex_;
	mutable std::condition_variable cv_;
	pid_t supervisorPid_ = -1;
	/// Exit code (or 128 plus signal) when this waiter reaped the supervisor; empty when it exited but its status is
	/// unknown (reaped elsewhere, for example by the kernel under SIGCHLD=SIG_IGN).
	std::optional<int> supervisorExitCode_;
	/// Latched once the supervisor is known to be gone, whether or not its exit status was obtained.
	bool supervisorExited_ = false;
	bool shutdownRequested_ = false;
	bool terminateWorkloadRequested_ = false;
	bool segmentBoundaryRequested_ = false;
};
} // namespace pmon::lin::ses::cap
