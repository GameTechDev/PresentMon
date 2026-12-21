// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include "CaptureSessionWorkload.h"
#include "ICaptureControllable.h"
#include "ICaptureController.h"
#include "SessionControlWaiter.h"

#include <Session/CaptureSessionConfig.h>
#include <Session/SessionLoadout.h>

#include <sys/types.h>

namespace pmon::lin::ses {
/// Live capture session driver (main thread after supervisor spawn).
class CaptureSession : public ICaptureControllable
{
	friend void RunCaptureCommand(CaptureSessionConfig config);
public:
	void SegmentBoundary() override;
	void TerminateWorkload() override;
	void TerminateSession() override;

	CaptureSession(const CaptureSession&) = delete;
	CaptureSession& operator=(const CaptureSession&) = delete;
	CaptureSession(CaptureSession&&) noexcept = delete;
	CaptureSession& operator=(CaptureSession&&) noexcept = delete;
	~CaptureSession() = default;
private:
	CaptureSession(CaptureSessionConfig config, SessionLoadout loadoutPlan, std::unique_ptr<SessionIpcListener> sessionIpcListener);

	void RunCaptureLoop_(pid_t supervisorPid);
	void StartCaptureControllers_();
	[[nodiscard]] CaptureSessionWorkload& EnsureActiveWorkload_();
	[[nodiscard]] bool IsShutdownPending_() const;

	CaptureSessionConfig config_;
	SessionLoadout loadoutPlan_;
	/// Shared IPC endpoint of every child; declared before the workload, which routes through it.
	std::unique_ptr<SessionIpcListener> sessionIpcListener_;
	cap::SessionControlWaiter control_;
	std::unique_ptr<CaptureSessionWorkload> activeWorkload_;
	bool workloadCaptureActive_ = false;
	std::vector<ICaptureController*> captureControllerPtrs_;
	std::vector<std::unique_ptr<ICaptureController>> captureControllers_;
};
} // namespace pmon::lin::ses
