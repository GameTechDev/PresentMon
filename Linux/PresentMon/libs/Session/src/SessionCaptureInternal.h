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

[[nodiscard]] std::optional<int> WaitChildNonBlocking(pid_t pid);

[[nodiscard]] SessionResult ValidateSessionTimingOptions(const SessionRunOptions& options);
void LogCaptureControlInfo(const SessionRunOptions& options, bool supervisorMultiWorkload);

/// Marks an episode active before notifying controllers, preserving immediate startup boundaries.
void ArmCaptureEpisode(bool& workloadCaptureActive, std::span<ICaptureController* const> controllers,
					   int64_t lockOnMonotonicNs);

/// True when \p workloadPid was reported and that process is no longer running (ESRCH from kill probe).
[[nodiscard]] bool KnownPresenterProcessExited(const std::optional<int>& workloadPid);

/// Sends SIGTERM and reaps \p supervisorPid when it is still running (spawn `--` child or Steam supervisor).
void TerminateSupervisorIfRunning(pid_t supervisorPid);

[[nodiscard]] pid_t ForkExecSupervisorProcess(std::span<const std::string> argv,
											  std::optional<std::string> workingDirectory,
											  const std::vector<std::string>& extraEnv);
} // namespace pmon::lin::ses::cap
