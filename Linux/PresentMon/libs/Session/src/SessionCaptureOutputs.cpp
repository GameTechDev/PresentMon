// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Session/SessionCaptureOutputs.h>
#include <Session/SessionRun.h>

#include "SessionCaptureInternal.h"

#include <cstdlib>
#include <csignal>
#include <filesystem>
#include <format>
#include <spdlog/spdlog.h>
#include <utility>

namespace fs = std::filesystem;
namespace pmon::lin::ses {
SessionError::SessionError(std::string message, const int exitCode)
	: std::runtime_error(std::move(message))
	, exitCode_(exitCode)
{}

void ValidateCaptureTimingCli(const bool captureHotkey, const bool captureSignals, const bool duration, const bool stop,
							  const bool delay, const std::optional<double> stopSeconds,
							  const std::optional<double> delaySeconds)
{
	if (captureHotkey && captureSignals) {
		throw SessionError("--capture-hotkey and --capture-signals are mutually exclusive", 2);
	}
	SessionRunOptions probe{};
	if (captureHotkey) {
		probe.timingControl = SessionTimingControl::HotkeyToggle;
	} else if (captureSignals) {
		probe.timingControl = SessionTimingControl::SignalToggle;
	} else if (duration || stop || delay) {
		probe.timingControl = SessionTimingControl::Timed;
	}
	if (duration) {
		probe.durationSeconds = 0.0;
	}
	if (stop) {
		probe.stopSeconds = stopSeconds.value_or(1.0);
	}
	if (delay) {
		probe.delaySeconds = delaySeconds.value_or(0.0);
	}
	const SessionResult validated = cap::ValidateSessionTimingOptions(probe);
	if (!validated.errorMessage.empty()) {
		throw SessionError(validated.errorMessage, 2);
	}
}

[[nodiscard]] std::optional<std::string> SupervisorLayoutArgvError(const SessionSupervisorLayout supervisorLayout,
																   const std::span<const std::string> childArgv)
{
	if (supervisorLayout == SessionSupervisorLayout::Supervisor) {
		if (!childArgv.empty()) {
			return "--steam cannot be used with a child command after '--'";
		}
		return std::nullopt;
	}
	if (childArgv.empty()) {
		return "requires a child command after '--'";
	}
	return std::nullopt;
}

void ApplyGravityMarkChildDefaults(std::vector<std::string>& childArgv, SessionRunOptions& options)
{
	if (childArgv.empty()) {
		return;
	}
	const fs::path exePath(childArgv.front());
	if (exePath.filename() != "GravityMark.x64") {
		return;
	}
	std::error_code ec;
	const fs::path resolved = fs::weakly_canonical(exePath, ec);
	if (ec) {
		return;
	}
	options.childWorkingDirectory = resolved.parent_path().string();
	childArgv.front() = "./GravityMark.x64";
	spdlog::debug("inferred GravityMark working directory: {}", *options.childWorkingDirectory);
}

fs::path ResolveDefaultOutName(const std::string& childExecutable)
{
	return fs::path(childExecutable).filename().stem();
}

void ThrowIfSupervisorExitFailed(const bool timedCapture, const SessionResult& result)
{
	if (!result.childExitCode || *result.childExitCode == 0) {
		return;
	}
	const bool stoppedByTimedCapture =
		timedCapture && *result.childExitCode == 128 + SIGTERM && result.captureFrameCount > 0;
	if (stoppedByTimedCapture) {
		return;
	}
	throw SessionError(std::format("child process exited with code {}", *result.childExitCode), *result.childExitCode);
}

void ThrowIfCaptureProducedNoFrames(const SessionResult& result, const std::string& cause)
{
	if (result.captureFrameCount == 0) {
		if (const char* allowEmpty = std::getenv("PMON_TEST_ALLOW_EMPTY_CAPTURE");
			allowEmpty != nullptr && allowEmpty[0] != '\0' && allowEmpty[0] != '0') {
			return;
		}
		throw SessionError("no present events captured: " + cause, 1);
	}
}
} // namespace pmon::lin::ses
