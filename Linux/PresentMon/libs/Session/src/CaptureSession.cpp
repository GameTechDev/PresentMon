// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "CaptureSession.h"
#include "SessionCaptureInternal.h"

#include "HotkeyCaptureController.h"
#include <Session/SessionCaptureOutputs.h>
#include "SignalCaptureController.h"
#include "SteamProcess.h"
#include "TimedCaptureController.h"
#include "WorkloadAutokill.h"
#include "SessionIpcListener.h"

#include <CommonUtilities/MonotonicClock.h>

#include <spdlog/spdlog.h>
#include <sys/types.h>

#include <chrono>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace util = pmon::lin::util;

namespace pmon::lin::ses {
namespace {
struct DirectSessionOutcome_
{
	std::size_t frameCount = 0;
	std::optional<int> supervisorExitCode;
};

struct WorkloadAutokillOnExit_
{
	bool enabled_ = false;
	CaptureSessionWorkload* workload_ = nullptr;
	pid_t childPid_ = -1;

	~WorkloadAutokillOnExit_()
	{
		if (!enabled_ || workload_ == nullptr) {
			return;
		}
		if (const std::optional<int> latched = workload_->PresentingWorkloadPid()) {
			AutokillPresentWorkload(*latched, childPid_);
		}
	}
};
[[nodiscard]] std::vector<std::unique_ptr<ICaptureController>> CreateCaptureControllers_(
	const CaptureSessionConfig& config)
{
	std::vector<std::unique_ptr<ICaptureController>> controllers;
	controllers.push_back(std::make_unique<SignalCaptureController>(config));
	if (config.runOptions.timingControl == SessionTimingControl::HotkeyToggle) {
		controllers.push_back(std::make_unique<HotkeyCaptureController>(config));
	}
	controllers.push_back(std::make_unique<TimedCaptureController>(config));
	return controllers;
}
} // namespace

void cap::ArmCaptureEpisode(bool& workloadCaptureActive, const std::span<ICaptureController* const> controllers,
							const int64_t lockOnMonotonicNs)
{
	workloadCaptureActive = true;
	for (ICaptureController* controller : controllers) {
		controller->OnPresenterLocked(lockOnMonotonicNs);
	}
}

CaptureSession::CaptureSession(CaptureSessionConfig config, SessionLoadout loadoutPlan,
							   std::unique_ptr<SessionIpcListener> sessionIpcListener)
	: config_(std::move(config))
	, loadoutPlan_(std::move(loadoutPlan))
	, sessionIpcListener_(std::move(sessionIpcListener))
	, captureControllers_(CreateCaptureControllers_(config_))
{
	captureControllerPtrs_.reserve(captureControllers_.size());
	for (const auto& controller : captureControllers_) {
		captureControllerPtrs_.push_back(controller.get());
		controller->Bind(*this);
	}
}

void CaptureSession::SegmentBoundary()
{
	// Drop toggles during presenter-idle wait so WaitForEvent is not flooded with unconsumed boundaries.
	if (workloadCaptureActive_ && activeWorkload_) {
		control_.RequestSegmentBoundary();
	}
}

void CaptureSession::TerminateWorkload() { control_.RequestTerminateWorkload(); }

void CaptureSession::TerminateSession()
{
	if (workloadCaptureActive_) {
		control_.RequestTerminateWorkload();
	}
	control_.RequestShutdown();
}

bool CaptureSession::IsShutdownPending_() const { return control_.IsShutdownPending(); }

CaptureSessionWorkload& CaptureSession::EnsureActiveWorkload_()
{
	if (!activeWorkload_) {
		activeWorkload_ = std::make_unique<CaptureSessionWorkload>(*sessionIpcListener_, loadoutPlan_, config_, control_);
	}
	return *activeWorkload_;
}

void CaptureSession::StartCaptureControllers_()
{
	for (const auto& controller : captureControllers_) {
		controller->Start();
	}
}

// Main-thread session driver after the supervisor child has been spawned.
//
// One outer loop covers all modes; behavior is selected with flags rather than separate entry points:
//   - multi (Steam --steam): supervisor stays alive; each game presenter triggers wait → episode → reset.
//   - direct non-toggle: wait for presenter lock once, one episode, validate frames / child exit at end.
//   - direct toggle (--capture-signals / --capture-hotkey): no presenter-wait phase; one long episode driven
//     by segment boundaries until the presenter exits or the session shuts down.
//
// Direct spawn (`--`): episodes end when the **presenting workload** exits; the wrapper (e.g. Proton) is stopped
// afterward. `--steam`: the Steam client stays up across games; episodes end per presenter; Ctrl-C stops everything.
//
// Async controllers (signal, hotkey, timed) enqueue into SessionControlWaiter; this thread waits via
// control_.WaitForEvent during presenter polling and inside CaptureSessionWorkload::RunEpisode.
// Supervisor child exit is detected inside the same WaitForEvent poll (no separate waitpid loop).
//
// supervisorPid is either the direct child after `--` or the long-lived Steam supervisor process.
void CaptureSession::RunCaptureLoop_(const pid_t supervisorPid)
{
	const bool multi = config_.IsSupervisorMultiWorkload();
	const bool directToggle = !multi && config_.IsToggleMode();
	// Multi and direct continuous capture wait for IPC/layer workload lock before OnPresenterLocked.
	// Direct toggle runs RunEpisode immediately; segments start on first SegmentBoundary only.
	const bool needPresenterWait = multi || !config_.IsToggleMode();

	CaptureSessionWorkload& workload = EnsureActiveWorkload_();
	workload.SetEpisodeCaptureControllers(captureControllerPtrs_);
	control_.SetSupervisorPid(supervisorPid);

	if (directToggle) {
		// Controllers may deliver toggles before RunEpisode; SegmentBoundary() checks this flag.
		workloadCaptureActive_ = true;
	}

	unsigned segmentIndex = 0;
	unsigned workloadCaptureIndex = 0;
	bool supervisorRunning = true;
	// After SIGHUP ends a workload, skip one lock-on with the same presenter pid (stale presenter).
	std::optional<pid_t> ignoreStaleLockOnPid;
	DirectSessionOutcome_ directOutcome;

	// Scope exit: SIGTERM presenting PID if direct continuous capture ends with auto-kill enabled.
	const WorkloadAutokillOnExit_ workloadAutokill{
		!multi && !config_.IsToggleMode() && config_.runOptions.autoKillPresentTarget,
		&workload,
		supervisorPid,
	};

	for (;;) {
		// Direct sessions do not spin forever; TerminateSession sets shutdown on the waiter.
		if (!multi && IsShutdownPending_()) {
			break;
		}

		// Filled during Phase A when needPresenterWait; used for SIGHUP stale-presenter dedup and segment metadata.
		std::optional<LockedWorkloadIdentity> lockedIdentitySnapshot;
		std::optional<pid_t> lockedPresenterPid;

		// --- Phase A (optional): wait for presenter, then arm timed/delay controllers from lock-on ---
		if (needPresenterWait) {
			if (multi) {
				spdlog::info("capture session: waiting for presenter (launch a workload)");
			}

			for (;;) {
				// Recorder lock or #workload_pid stream once coordinator/subscriptions exist.
				if (workload.PresentingWorkloadPid()) {
					break;
				}
				// Also wakes on shutdown, SIGHUP→TerminateWorkload, supervisor exit, or spurious segment flags.
				const auto control = control_.WaitForEvent(std::chrono::milliseconds(cap::kPollSliceMs));
				if (control == cap::CaptureControlEvent::TerminateWorkload && multi &&
					!workload.PresentingWorkloadPid()) {
					spdlog::warn("SIGHUP ignored: no active game target to terminate");
				}
				if (control == cap::CaptureControlEvent::Shutdown) {
					break;
				}
				if (control == cap::CaptureControlEvent::SupervisorExit) {
					const std::optional<int> exitCode = control_.SupervisorExitCode();
					if (multi) {
						supervisorRunning = false;
						if (exitCode) {
							spdlog::info("capture session: supervisor pid={} exited (exit_code={})", supervisorPid,
										 *exitCode);
						}
					} else {
						directOutcome.supervisorExitCode = exitCode;
						if (exitCode) {
							spdlog::info("child pid={} exited before workload lock (exit_code={})", supervisorPid,
										 *exitCode);
						}
					}
					break;
				}
				if (IsShutdownPending_()) {
					break;
				}
			}

			// Presenter wait ended: leave outer loop if session/supervisor is done.
			if (multi && (!supervisorRunning || IsShutdownPending_())) {
				break;
			}
			if (!multi && directOutcome.supervisorExitCode) {
				break;
			}
			if (!workload.PresentingWorkloadPid()) {
				// Multi: child exited wait but supervisor still up — poll again. Direct: nothing to capture.
				if (!multi) {
					break;
				}
				continue;
			}

			const std::optional<pid_t> lockedPid = workload.PresentingWorkloadPid();
			lockedPresenterPid = lockedPid;
			const int64_t lockOnNs = util::MonotonicNowNs();
			if (lockedPid) {
				spdlog::info("capture session: locked presenter pid={}", *lockedPid);
			}
			workload.OnPresenterLocked();
			workload.SnapshotLockedWorkloadIdentity();
			lockedIdentitySnapshot = workload.LockedWorkloadIdentitySnapshot();
			if (multi && lockedIdentitySnapshot && lockedIdentitySnapshot->steamAppId) {
				spdlog::info("capture session: locked app id={} name='{}'", *lockedIdentitySnapshot->steamAppId,
							 lockedIdentitySnapshot->steamAppName);
			}

			if (multi && ignoreStaleLockOnPid && lockedPresenterPid && *lockedPresenterPid == *ignoreStaleLockOnPid) {
				spdlog::info("capture session: ignoring stale lock-on for pid={}", *ignoreStaleLockOnPid);
				workload.ResetForNextGame();
				ignoreStaleLockOnPid.reset();
				continue;
			}
			ignoreStaleLockOnPid.reset();

			// Drop segment/terminate bits from a prior episode; shutdown stays latched.
			control_.ResetEpisodeFlags();
			// Timed controllers may publish the initial segment boundary immediately from OnPresenterLocked.
			// Mark the episode active first so SegmentBoundary does not discard that recording-start event.
			cap::ArmCaptureEpisode(workloadCaptureActive_, captureControllerPtrs_, lockOnNs);
		}

		// --- Phase B: one blocking episode (RunEpisode owns the control wait loop) ---
		// Toggle modes pass &segmentIndex so each finalized segment gets _NNN in the filename.
		unsigned* segmentIndexPtr = config_.IsToggleMode() ? &segmentIndex : nullptr;
		const CaptureWorkloadEpisodeOutcome captureOutcome = workload.RunEpisode(supervisorPid, segmentIndexPtr);
		workloadCaptureActive_ = false;

		if (IsShutdownPending_()) {
			if (multi) {
				break;
			}
			directOutcome.frameCount = captureOutcome.frameCount;
			directOutcome.supervisorExitCode = captureOutcome.supervisorExitCode;
			workload.Teardown();
			break;
		}

		// --- Phase C: Steam daemon loops; direct paths record outcome and exit outer loop ---
		if (multi) {
			if (captureOutcome.endedBySighup && lockedPresenterPid) {
				ignoreStaleLockOnPid = *lockedPresenterPid;
			}
			if (config_.IsToggleMode()) {
				spdlog::info("capture session: workload capture {} complete (toggle)", workloadCaptureIndex + 1);
			} else if (captureOutcome.frameCount == 0) {
				spdlog::warn("capture session: workload capture {} produced 0 frames", workloadCaptureIndex + 1);
			} else {
				spdlog::info("capture session: workload capture {} finished with {} frames", workloadCaptureIndex + 1,
							 captureOutcome.frameCount);
			}
			++workloadCaptureIndex;
			workload.ResetForNextGame();
			continue;
		}

		directOutcome.frameCount = captureOutcome.frameCount;
		directOutcome.supervisorExitCode = captureOutcome.supervisorExitCode;
		if (directToggle) {
			workload.Teardown();
			spdlog::info("toggle capture session complete: segments={}", segmentIndex);
			break;
		}

		workload.Teardown();
		spdlog::info("capture complete: frames={}", directOutcome.frameCount);
		break;
	}

	// The episode's control waiter may already have reaped the supervisor even when supervisorRunning is still
	// set (shutdown latched as the episode returned), so only signal it while it is still our unreaped child.
	(void)cap::TerminateSupervisorIfRunning(supervisorPid);

	// --- Session shutdown: multi stops the optional Steam client; direct may validate below ---
	if (multi) {
		if (config_.runOptions.supervisorSpawnSteamClient) {
			EnsureSteamClientStopped();
		}
		workload.Teardown();
		spdlog::info("capture session: exiting after {} workload capture(s)", workloadCaptureIndex);
		return;
	}

	// Direct continuous only: fail fast on empty capture or non-zero child exit (timed capture exempt).
	if (!config_.IsToggleMode()) {
		SessionResult frameProbe{};
		frameProbe.captureFrameCount = directOutcome.frameCount;
		const ipc::RecorderReactorSnapshot reactor = sessionIpcListener_->ReactorSnapshot();
		const msr::present::FrameChannelStats frame = sessionIpcListener_->Frame().Stats();
		std::string cause = "no graphics runtime connected (is the Vulkan layer loaded?)";
		if (reactor.rejectedBuild > 0 || reactor.rejectedProtocol > 0) {
			cause = std::format("the recorder rejected {} graphics runtime connection(s) from another build (see the "
								"ipc.hello.rejected log); reinstall the injection runtime next to this presentmon",
								reactor.rejectedBuild + reactor.rejectedProtocol);
		} else if (frame.connections > 0) {
			cause = std::format("{} graphics runtime(s) connected and reported {} present(s); none was ingested",
								frame.connections, frame.presentsReceived);
		}
		ThrowIfCaptureProducedNoFrames(frameProbe, cause);
		if (directOutcome.supervisorExitCode && *directOutcome.supervisorExitCode != 0) {
			const bool timedCapture =
				static_cast<bool>(config_.runOptions.durationSeconds || config_.runOptions.stopSeconds);
			SessionResult probe{};
			probe.childExitCode = directOutcome.supervisorExitCode;
			probe.captureFrameCount = directOutcome.frameCount;
			ThrowIfSupervisorExitFailed(timedCapture, probe);
		}
	}
}
} // namespace pmon::lin::ses
