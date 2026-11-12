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
	std::optional<int> supervisorExitCode_;
	bool shutdownRequested_ = false;
	bool terminateWorkloadRequested_ = false;
	bool segmentBoundaryRequested_ = false;
};
} // namespace pmon::lin::ses::cap
