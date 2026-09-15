// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Session/CaptureSessionConfig.h>
#include "CaptureSessionErrors.h"

#include "SessionCaptureInternal.h"

#include <Session/SessionCaptureOutputs.h>

namespace pmon::lin::ses {
bool CaptureSessionConfig::IsToggleMode() const { return cap::IsToggleTiming(runOptions.timingControl); }

bool CaptureSessionConfig::IsSupervisorMultiWorkload() const
{
	return runOptions.supervisorLayout == SessionSupervisorLayout::Supervisor;
}

void CaptureSessionConfig::Validate() const
{
	if (const auto argvError = SupervisorLayoutArgvError(runOptions.supervisorLayout, runOptions.childArgv)) {
		ThrowCaptureSessionError(*argvError, 2);
	}
	const SessionResult timingProbe = cap::ValidateSessionTimingOptions(runOptions);
	if (!timingProbe.errorMessage.empty()) {
		ThrowCaptureSessionError(timingProbe.errorMessage, 2);
	}
}
} // namespace pmon::lin::ses
