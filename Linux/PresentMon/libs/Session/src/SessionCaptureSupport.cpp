// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "SessionCaptureInternal.h"

#include <spdlog/spdlog.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <format>

namespace pmon::lin::ses::cap {
[[nodiscard]] std::optional<int> WaitChildNonBlocking(const pid_t pid)
{
	int status = 0;
	const pid_t waited = waitpid(pid, &status, WNOHANG);
	if (waited != pid) {
		return std::nullopt;
	}
	if (WIFEXITED(status)) {
		return WEXITSTATUS(status);
	}
	if (WIFSIGNALED(status)) {
		return 128 + WTERMSIG(status);
	}
	return -1;
}

[[nodiscard]] bool KnownPresenterProcessExited(const std::optional<int>& workloadPid)
{
	if (!workloadPid || *workloadPid <= 0) {
		return false;
	}
	if (kill(*workloadPid, 0) == 0) {
		return false;
	}
	return errno == ESRCH;
}

void TerminateSupervisorIfRunning(const pid_t supervisorPid)
{
	if (supervisorPid <= 0) {
		return;
	}
	if (WaitChildNonBlocking(supervisorPid)) {
		return;
	}
	spdlog::info("capture session: stopping supervisor pid={}", supervisorPid);
	if (kill(supervisorPid, SIGTERM) != 0) {
		spdlog::warn("capture session: SIGTERM supervisor pid={} failed: {}", supervisorPid, std::strerror(errno));
		return;
	}
	(void)waitpid(supervisorPid, nullptr, 0);
}

[[nodiscard]] SessionResult ValidateSessionTimingOptions(const SessionRunOptions& options)
{
	SessionResult result{};
	if (options.delaySeconds && *options.delaySeconds < 0.0) {
		result.errorMessage = "delay seconds must be non-negative";
		return result;
	}
	if (options.durationSeconds && options.stopSeconds) {
		result.errorMessage = "--duration and --stop are mutually exclusive";
		return result;
	}
	if (IsToggleTiming(options.timingControl) &&
		(options.durationSeconds || options.stopSeconds || options.delaySeconds)) {
		result.errorMessage = "toggle capture is mutually exclusive with --duration, --stop, and --delay";
		return result;
	}
	if (options.delaySeconds && !options.durationSeconds && !options.stopSeconds) {
		result.errorMessage = "--delay requires --duration or --stop";
		return result;
	}
	if (options.stopSeconds && options.delaySeconds && *options.stopSeconds <= *options.delaySeconds) {
		result.errorMessage = "--stop must be greater than --delay";
		return result;
	}
	return result;
}

void LogCaptureControlInfo(const SessionRunOptions& options, const bool supervisorMultiWorkload)
{
	const pid_t selfPid = getpid();
	switch (options.timingControl) {
	case SessionTimingControl::HotkeyToggle:
		{
			const std::string spec = options.hotkeyBindingSpec && !options.hotkeyBindingSpec->empty()
										 ? *options.hotkeyBindingSpec
										 : "ctrl+shift+c";
			spdlog::info("capture control: hotkey toggle combo='{}' (press to start/stop recording)", spec);
			break;
		}
	case SessionTimingControl::SignalToggle:
		spdlog::info("capture control: send SIGUSR1 to pid={} to start/stop recording", selfPid);
		break;
	case SessionTimingControl::Timed:
		if (options.durationSeconds) {
			const auto delayNote =
				options.delaySeconds ? std::format(" delay_s={}", *options.delaySeconds) : std::string{};
			spdlog::info("capture control: timed duration_s={}{}", *options.durationSeconds, delayNote);
		} else if (options.stopSeconds) {
			const auto delayNote =
				options.delaySeconds ? std::format(" delay_s={}", *options.delaySeconds) : std::string{};
			spdlog::info("capture control: timed stop_s={}{}", *options.stopSeconds, delayNote);
		} else {
			spdlog::info("capture control: timed (flags set without duration/stop)");
		}
		break;
	case SessionTimingControl::RunUntilChildExit:
	default:
		spdlog::info("capture control: default (record until {} exits)",
					 supervisorMultiWorkload ? "presenter" : "presenter");
		break;
	}
	if (supervisorMultiWorkload) {
		spdlog::info(
			"capture control: send SIGHUP to pid={} to terminate the active workload (supervisor keeps running)",
			selfPid);
		spdlog::info("capture control: Ctrl-C / SIGINT ends the session and stops the Steam supervisor");
	} else {
		spdlog::info("capture control: send SIGHUP to pid={} to end the capture session (same as SIGINT)", selfPid);
	}
}
} // namespace pmon::lin::ses::cap
