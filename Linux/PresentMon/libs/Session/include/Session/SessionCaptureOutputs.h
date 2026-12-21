// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Session/SessionRun.h>

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace pmon::lin::ses {
struct SessionError : public std::runtime_error
{
	SessionError(std::string message, int exitCode);
	[[nodiscard]] int ExitCode() const { return exitCode_; }
private:
	int exitCode_;
};

struct SessionCaptureOutputOptions
{
	bool writeSummary = false;
	/// Frame CSV includes every public catalog column (including rows with no resolved stream).
	bool allFrameCsvColumns = false;
	/// Frame CSV retains the first present on each swap chain with an NA between-presents interval.
	bool keepFirstFrame = false;
};

[[nodiscard]] std::optional<std::string> SupervisorLayoutArgvError(SessionSupervisorLayout supervisorLayout,
																   std::span<const std::string> childArgv);
void ValidateCaptureTimingCli(bool captureHotkey, bool captureSignals, bool duration, bool stop, bool delay,
							  std::optional<double> stopSeconds, std::optional<double> delaySeconds);
void ApplyGravityMarkChildDefaults(std::vector<std::string>& childArgv, SessionRunOptions& options);

[[nodiscard]] std::filesystem::path ResolveDefaultOutName(const std::string& childExecutable);

void ThrowIfSupervisorExitFailed(bool timedCapture, const SessionResult& result);
/// Throws when the capture wrote no frames; `cause` explains why (from the IPC recorder's counters).
void ThrowIfCaptureProducedNoFrames(const SessionResult& result, const std::string& cause);
} // namespace pmon::lin::ses
