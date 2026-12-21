// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "SessionCaptureInternal.h"

#include <spdlog/spdlog.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstring>
#include <format>
#include <thread>

namespace chro = std::chrono;

namespace pmon::lin::ses::cap {
namespace {
/// How long a supervisor may take to exit after SIGTERM before it is killed.
constexpr chro::seconds kSupervisorStopTimeout_{5};
/// Pause between exit polls while a supervisor is stopping.
constexpr chro::milliseconds kSupervisorPollInterval_{20};
} // namespace

[[nodiscard]] ChildPoll WaitChildNonBlocking(const pid_t pid)
{
	for (;;) {
		int status = 0;
		const pid_t waited = waitpid(pid, &status, WNOHANG);
		if (waited == pid) {
			int exitCode = -1;
			if (WIFEXITED(status)) {
				exitCode = WEXITSTATUS(status);
			} else if (WIFSIGNALED(status)) {
				exitCode = 128 + WTERMSIG(status);
			}
			return ChildPoll{.state = ChildPollState::Reaped, .exitCode = exitCode};
		}
		if (waited == 0) {
			return ChildPoll{.state = ChildPollState::Running, .exitCode = 0};
		}
		if (errno == EINTR) {
			continue;
		}
		// ECHILD means this pid is not our unreaped child. Any other errno is also unsafe to signal.
		if (errno != ECHILD) {
			spdlog::warn("capture session: waitpid pid={} failed: {}", pid, std::strerror(errno));
		}
		return ChildPoll{.state = ChildPollState::NotOurChild, .exitCode = 0};
	}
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

std::optional<int> TerminateSupervisorIfRunning(const pid_t supervisorPid)
{
	if (supervisorPid <= 0) {
		return std::nullopt;
	}
	const ChildPoll poll = WaitChildNonBlocking(supervisorPid);
	if (poll.state == ChildPollState::Reaped) {
		return poll.exitCode;
	}
	// Already reaped (or never our child). kill() here can hit a recycled pid.
	if (poll.state == ChildPollState::NotOurChild) {
		spdlog::debug("capture session: supervisor pid={} is not an unreaped child", supervisorPid);
		return std::nullopt;
	}
	spdlog::info("capture session: stopping supervisor pid={}", supervisorPid);
	if (kill(supervisorPid, SIGTERM) != 0) {
		if (errno == ESRCH) {
			spdlog::debug("capture session: supervisor pid={} exited before SIGTERM", supervisorPid);
			return std::nullopt;
		}
		spdlog::warn("capture session: SIGTERM supervisor pid={} failed: {}", supervisorPid, std::strerror(errno));
		return std::nullopt;
	}
	// SIGTERM is not guaranteed to stop a supervisor (it may be stuck on a child that ignores the signal), so the
	// wait polls against a deadline and escalates to SIGKILL instead of blocking shutdown forever.
	const auto deadline = chro::steady_clock::now() + kSupervisorStopTimeout_;
	bool killed = false;
	for (;;) {
		int status = 0;
		const pid_t waited = waitpid(supervisorPid, &status, WNOHANG);
		if (waited == supervisorPid) {
			if (WIFEXITED(status)) {
				return WEXITSTATUS(status);
			}
			if (WIFSIGNALED(status)) {
				return 128 + WTERMSIG(status);
			}
			return -1;
		}
		if (waited == 0) {
			if (!killed && chro::steady_clock::now() >= deadline) {
				spdlog::warn("capture session: supervisor pid={} did not exit within {} s of SIGTERM; sending SIGKILL",
							 supervisorPid, chro::duration_cast<chro::seconds>(kSupervisorStopTimeout_).count());
				(void)kill(supervisorPid, SIGKILL);
				killed = true;
			}
			std::this_thread::sleep_for(kSupervisorPollInterval_);
			continue;
		}
		if (waited < 0 && errno == EINTR) {
			continue;
		}
		if (waited < 0 && errno == ECHILD) {
			return std::nullopt;
		}
		spdlog::warn("capture session: reap supervisor pid={} failed: {}", supervisorPid, std::strerror(errno));
		return std::nullopt;
	}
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
		// Multi-workload episodes end when the presenting workload exits; the supervisor keeps running.
		spdlog::info("capture control: default (record until {} exits)",
					 supervisorMultiWorkload ? "the presenting workload" : "the child");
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
