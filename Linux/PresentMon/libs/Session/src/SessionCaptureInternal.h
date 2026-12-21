// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Session/SessionRun.h>

#include <optional>
#include <span>
#include <string>
#include <vector>

namespace pmon::lin::ses {
class ICaptureController;
}

namespace pmon::lin::ses::cap {
inline constexpr int kPollSliceMs = 50;

[[nodiscard]] inline bool IsToggleTiming(const SessionTimingControl timingControl) noexcept
{
	return timingControl == SessionTimingControl::HotkeyToggle || timingControl == SessionTimingControl::SignalToggle;
}

/// Non-blocking wait on a direct child. Distinguishes "still running" from "already gone" so a later
/// SIGTERM is not sent to a pid the kernel may have reused.
enum class ChildPollState
{
	/// The child is still running.
	Running,
	/// This call reaped the child. exitCode holds the wait status.
	Reaped,
	/// The pid is not our unreaped child (already reaped, or never ours).
	NotOurChild,
};

/// Outcome of WaitChildNonBlocking. exitCode is set only when state is Reaped.
struct ChildPoll
{
	/// Running, just reaped, or not our child.
	ChildPollState state = ChildPollState::Running;
	/// Process exit code, or 128 plus the terminating signal. Meaningful only when state is Reaped.
	int exitCode = 0;
};

/// Polls pid without blocking. Retries when waitpid is interrupted. Logs and returns NotOurChild on any
/// other waitpid failure so the caller does not signal a pid it does not own.
[[nodiscard]] ChildPoll WaitChildNonBlocking(pid_t pid);

[[nodiscard]] SessionResult ValidateSessionTimingOptions(const SessionRunOptions& options);
void LogCaptureControlInfo(const SessionRunOptions& options, bool supervisorMultiWorkload);

/// Marks an episode active before notifying controllers, preserving immediate startup boundaries.
void ArmCaptureEpisode(bool& workloadCaptureActive, std::span<ICaptureController* const> controllers,
					   int64_t lockOnMonotonicNs);

/// True when \p workloadPid was reported and that process is no longer running (ESRCH from kill probe).
[[nodiscard]] bool KnownPresenterProcessExited(const std::optional<int>& workloadPid);

/// SIGTERMs and reaps supervisorPid when that pid is still our running child (spawn `--` child or Steam
/// supervisor). An already-reaped pid, or one that exits before the signal, is left alone and not warned.
/// Returns the exit code (or 128 plus the signal) when this call reaped the child, empty otherwise.
std::optional<int> TerminateSupervisorIfRunning(pid_t supervisorPid);

[[nodiscard]] pid_t ForkExecSupervisorProcess(std::span<const std::string> argv,
											  std::optional<std::string> workingDirectory,
											  const std::vector<std::string>& extraEnv);
} // namespace pmon::lin::ses::cap
