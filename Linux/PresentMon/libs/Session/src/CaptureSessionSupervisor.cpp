// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "CaptureSessionSupervisor.h"
#include "CaptureSessionErrors.h"

#include "SessionCaptureInternal.h"

#include "SteamProcess.h"

namespace pmon::lin::ses {
void ResolveCaptureSupervisorPlan(const SessionRunOptions& options, CaptureSessionSupervisorPlan& plan)
{
	if (options.supervisorLayout == SessionSupervisorLayout::Direct) {
		plan.argv.assign(options.childArgv.begin(), options.childArgv.end());
		plan.workingDirectory = options.childWorkingDirectory;
		return;
	}
	if (!options.supervisorSpawnSteamClient) {
		ThrowCaptureSessionError("supervisor layout requires a configured supervisor spawn (e.g. --steam)", 2);
	}
	if (IsSteamClientRunning()) {
		ThrowCaptureSessionError("Steam is already running; quit Steam and start it with presentmon --steam", 2);
	}
	const std::string steamExe = FindSteamExecutable();
	if (steamExe.empty()) {
		ThrowCaptureSessionError("could not find 'steam' executable on PATH", 1);
	}
	plan.argv = {steamExe};
}

pid_t SpawnCaptureSupervisor(const CaptureSessionSupervisorPlan& plan, const std::span<const std::string> extraEnv)
{
	const std::vector<std::string> env(extraEnv.begin(), extraEnv.end());
	const pid_t pid = pmon::lin::ses::cap::ForkExecSupervisorProcess(plan.argv, plan.workingDirectory, env);
	if (pid < 0) {
		ThrowCaptureSessionError("fork failed", 1);
	}
	return pid;
}
} // namespace pmon::lin::ses
