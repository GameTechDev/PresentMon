// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "SessionControlWaiter.h"

#include "SessionCaptureInternal.h"

#include <spdlog/spdlog.h>

namespace pmon::lin::ses::cap {
namespace chro = std::chrono;

void SessionControlWaiter::SetSupervisorPid(const pid_t pid)
{
	const std::lock_guard lock(mutex_);
	supervisorPid_ = pid;
	supervisorExitCode_.reset();
	supervisorExited_ = false;
}

std::optional<int> SessionControlWaiter::SupervisorExitCode() const
{
	const std::lock_guard lock(mutex_);
	return supervisorExitCode_;
}

CaptureControlEvent SessionControlWaiter::PollSupervisorExit_()
{
	if (supervisorExited_) {
		return CaptureControlEvent::SupervisorExit;
	}
	if (supervisorPid_ <= 0) {
		return CaptureControlEvent::None;
	}
	const ChildPoll poll = WaitChildNonBlocking(supervisorPid_);
	if (poll.state == ChildPollState::Reaped) {
		supervisorExitCode_ = poll.exitCode;
		supervisorExited_ = true;
		supervisorPid_ = -1;
		return CaptureControlEvent::SupervisorExit;
	}
	if (poll.state == ChildPollState::NotOurChild) {
		// The supervisor was spawned as our child, so it is no longer waitable only because someone else reaped it
		// (the kernel does when SIGCHLD is SIG_IGN). Treat that as an exit with unknown status instead of polling a
		// terminal state forever.
		spdlog::info("capture session: supervisor pid={} exited; its status was reaped elsewhere", supervisorPid_);
		supervisorExited_ = true;
		supervisorPid_ = -1;
		return CaptureControlEvent::SupervisorExit;
	}
	return CaptureControlEvent::None;
}

void SessionControlWaiter::NotifyAll() const { cv_.notify_all(); }

void SessionControlWaiter::RequestShutdown()
{
	const std::lock_guard lock(mutex_);
	shutdownRequested_ = true;
	NotifyAll();
}

void SessionControlWaiter::RequestTerminateWorkload()
{
	const std::lock_guard lock(mutex_);
	terminateWorkloadRequested_ = true;
	NotifyAll();
}

void SessionControlWaiter::RequestSegmentBoundary()
{
	const std::lock_guard lock(mutex_);
	segmentBoundaryRequested_ = true;
	NotifyAll();
}

void SessionControlWaiter::ResetEpisodeFlags()
{
	const std::lock_guard lock(mutex_);
	terminateWorkloadRequested_ = false;
	segmentBoundaryRequested_ = false;
}

bool SessionControlWaiter::IsShutdownPending() const
{
	const std::lock_guard lock(mutex_);
	return shutdownRequested_;
}

CaptureControlEvent SessionControlWaiter::PollSupervisorExit()
{
	const std::lock_guard lock(mutex_);
	return PollSupervisorExit_();
}

CaptureControlEvent SessionControlWaiter::WaitForEvent(const chro::milliseconds maxWait)
{
	std::unique_lock lock(mutex_);
	if (maxWait.count() > 0) {
		(void)cv_.wait_for(lock, maxWait, [this] {
			return shutdownRequested_ || terminateWorkloadRequested_ || segmentBoundaryRequested_;
		});
	}
	if (shutdownRequested_) {
		return CaptureControlEvent::Shutdown;
	}
	if (terminateWorkloadRequested_) {
		terminateWorkloadRequested_ = false;
		return CaptureControlEvent::TerminateWorkload;
	}
	if (segmentBoundaryRequested_) {
		segmentBoundaryRequested_ = false;
		return CaptureControlEvent::SegmentBoundary;
	}
	if (PollSupervisorExit_() == CaptureControlEvent::SupervisorExit) {
		return CaptureControlEvent::SupervisorExit;
	}
	return CaptureControlEvent::None;
}
} // namespace pmon::lin::ses::cap
