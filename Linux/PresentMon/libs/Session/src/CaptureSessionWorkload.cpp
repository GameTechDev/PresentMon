// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "CaptureSessionWorkload.h"
#include "StaticExportSeeding.h"

#include "SessionCaptureInternal.h"

#include <Session/SessionActivation.h>
#include <Session/SessionRun.h>
#include "WorkloadAutokill.h"

#include <CommonUtilities/MonotonicClock.h>
#include <Measurement/StreamEvent.h>

#include <signal.h>
#include <spdlog/spdlog.h>
#include <sys/types.h>

#include <chrono>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

namespace util = pmon::lin::util;

namespace pmon::lin::ses {
namespace msr = pmon::lin::msr;
namespace chro = std::chrono;

namespace {
[[nodiscard]] bool UsesTimedLimit_(const SessionRunOptions& options)
{
	return options.durationSeconds.has_value() || options.stopSeconds.has_value();
}

[[nodiscard]] std::optional<std::string> StaticStringMeasurement_(const msr::StreamPayload& value)
{
	if (const auto* asString = std::get_if<std::string>(&value)) {
		return *asString;
	}
	return std::nullopt;
}

[[nodiscard]] std::optional<std::uint32_t> StaticAppIdMeasurement_(const msr::StreamPayload& value)
{
	if (const auto* asU32 = std::get_if<std::uint32_t>(&value)) {
		return *asU32;
	}
	if (const auto* asI32 = std::get_if<std::int32_t>(&value)) {
		if (*asI32 > 0) {
			return static_cast<std::uint32_t>(*asI32);
		}
	}
	return std::nullopt;
}

[[nodiscard]] std::optional<int> WorkloadPidFromStaticQuery_(const CaptureSessionWorkload& workload)
{
	if (const std::optional<int> latched = workload.LockedPresenterPid()) {
		return latched;
	}
	if (const std::optional<msr::StreamPayload> value = workload.QueryStaticStream("#workload_pid", std::nullopt)) {
		if (const auto* asI32 = std::get_if<std::int32_t>(&*value)) {
			return *asI32;
		}
	}
	return std::nullopt;
}

inline constexpr int kPresenterDrainMaxSlices = 600;

void SleepMs(const int ms)
{
	if (ms <= 0) {
		return;
	}
	std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}
} // namespace

CaptureSessionWorkload::CaptureSessionWorkload(SessionIpcListener& sessionIpcListener,
											   const SessionLoadout& loadoutPlan, const CaptureSessionConfig& config,
											   cap::SessionControlWaiter& control)
	: sessionIpcListener_(sessionIpcListener)
	, loadoutPlan_(loadoutPlan)
	, config_(config)
	, control_(control)
	, overlay_(sessionIpcListener.Overlay())
	, frameExportColumns_(loadoutPlan.frameExportColumns)
	, sessionGpuId_(loadoutPlan.sessionGpuId)
	, ipcBaseline_(CaptureSegmentIpcCounters(sessionIpcListener.ReactorSnapshot(), sessionIpcListener.Frame().Stats()))
{
	// The first interval starts here, so its backlog peak must not include earlier traffic.
	sessionIpcListener_.ResetQueuedBytePeaks();
}

SegmentIpcEvent CaptureSessionWorkload::CloseIpcInterval(const std::optional<unsigned> segmentIndex,
														 const std::size_t framesWritten, const double wallSeconds)
{
	// One snapshot feeds both the event and the next baseline so no change falls between intervals.
	const ipc::RecorderReactorSnapshot reactor = sessionIpcListener_.ReactorSnapshot();
	const msr::present::FrameChannelStats frame = sessionIpcListener_.Frame().Stats();
	std::optional<SegmentOverlayStats> overlayStats;
	if (const ovl::OverlayRecorder* overlay = sessionIpcListener_.Overlay()) {
		const ovl::OverlayChannelStats stats = overlay->Stats();
		overlayStats = SegmentOverlayStats{.connections = stats.connections, .presenterPid = stats.presenterPid};
	}
	SegmentIpcEvent event = BuildSegmentIpcEvent(
		SegmentIpcContext{
			.segmentIndex = segmentIndex,
			.framesWritten = framesWritten,
			.wallSeconds = wallSeconds,
			.lockedPid = LockedPresenterPid(),
		},
		reactor, frame, overlayStats, ipcBaseline_);
	ipcBaseline_ = CaptureSegmentIpcCounters(reactor, frame);
	sessionIpcListener_.ResetQueuedBytePeaks();
	return event;
}

void CaptureSessionWorkload::SetEpisodeCaptureControllers(const std::span<ICaptureController* const> controllers)
{
	episodeControllers_ = controllers;
}

void CaptureSessionWorkload::EnsureMeasurementCoordinator_()
{
	if (!coordinator_) {
		coordinator_ = msr::StreamCoordinator::CreateWithCoreProviders(&sessionIpcListener_.Frame());
	}
}

void CaptureSessionWorkload::MaterializeLockedWorkloadStaticExports_()
{
	EnsureMeasurementCoordinator_();
	if (const std::optional<int> lockedPid = sessionIpcListener_.Frame().LockedPresenterPid()) {
		coordinator_->MaterializeWorkloadStaticStreams(*lockedPid);
	}
	const msr::StreamCatalog catalog = coordinator_->GetStreamCatalog();
	frameExportColumns_ = BuildFrameExportColumns(catalog, loadoutPlan_.loadout, sessionGpuId_, *coordinator_,
												  config_.outputOptions.allFrameCsvColumns);
}

void CaptureSessionWorkload::ApplyLoadoutSubscriptions(CaptureSessionSegment& segment)
{
	if (workloadSubscriptionsActive_) {
		return;
	}
	MaterializeLockedWorkloadStaticExports_();
	const msr::StreamCatalog catalog = coordinator_->GetStreamCatalog();
	streamIdToCatalogId_.clear();
	AppendSubscriptionsFromLoadout(*coordinator_, segment.FrameCollector(), loadoutPlan_.loadout, catalog,
								   streamIdToCatalogId_);
	AppendSubscriptionsFromLoadout(*coordinator_, segment.SummaryAccumulator(), loadoutPlan_.loadout, catalog,
								   streamIdToCatalogId_);
	if (loadoutPlan_.includePresentMetrics) {
		AppendPresentCorrelationSubscriptions(*coordinator_, segment.FrameCollector(), catalog, streamIdToCatalogId_);
		AppendPresentCorrelationSubscriptions(*coordinator_, segment.SummaryAccumulator(), catalog,
											  streamIdToCatalogId_);
	}
	std::unordered_map<std::uint32_t, msr::StreamValueFormat> streamIdToValueFormat;
	std::unordered_map<std::uint32_t, msr::StreamAggregationBinding> streamIdToAggregationBinding;
	for (const auto& [streamValue, _catalogId] : streamIdToCatalogId_) {
		if (const std::optional<msr::StreamResolvedDescriptor> resolved =
				coordinator_->DescribeStream(msr::StreamId{streamValue})) {
			streamIdToAggregationBinding.emplace(streamValue, resolved->aggregationBinding);
		}
	}
	for (const SessionLoadout::FrameExportColumn& column : frameExportColumns_) {
		if (column.leaf.streamId) {
			streamIdToValueFormat.emplace(column.leaf.streamId->value, column.leaf.valueFormat);
		}
	}
	segment.BindStreamCatalog(streamIdToCatalogId_, std::move(streamIdToAggregationBinding),
							  std::move(streamIdToValueFormat));
	if (overlay_ != nullptr) {
		// Synthetic loadout entries for the overlay's streams; device scope follows the session loadout.
		std::vector<SessionLoadout::Entry> overlayLoadout;
		for (const std::string& catalogId : overlay_->RequiredStreams()) {
			SessionLoadout::Entry entry{
				.catalogId = catalogId, .periodNs = std::nullopt, .logicalDeviceId = std::nullopt};
			for (const SessionLoadout::Entry& planned : loadoutPlan_.loadout) {
				if (planned.catalogId == catalogId) {
					entry.periodNs = planned.periodNs;
					entry.logicalDeviceId = planned.logicalDeviceId;
					break;
				}
			}
			overlayLoadout.push_back(std::move(entry));
		}
		std::unordered_map<std::uint32_t, std::string> overlayStreams;
		AppendSubscriptionsFromLoadout(*coordinator_, overlay_->Sink(), overlayLoadout, catalog, overlayStreams);
		std::unordered_map<std::string, msr::StreamId> catalogToStream;
		std::unordered_map<std::uint32_t, msr::StreamAggregationBinding> overlayBindings;
		for (const auto& entry : overlayStreams) {
			catalogToStream.emplace(entry.second, msr::StreamId{entry.first});
			if (const std::optional<msr::StreamResolvedDescriptor> resolved =
					coordinator_->DescribeStream(msr::StreamId{entry.first})) {
				overlayBindings.emplace(entry.first, resolved->aggregationBinding);
			}
		}
		overlay_->ResolveStreams(catalogToStream, overlayBindings);
		spdlog::info("overlay recorder: {} of {} stream(s) bound", overlayStreams.size(), overlayLoadout.size());
	}
	workloadSubscriptionsActive_ = true;
	spdlog::info("capture workload: subscriptions active ({} stream(s))", streamIdToCatalogId_.size());
}

void CaptureSessionWorkload::Teardown()
{
	frameExportColumns_.clear();
	streamIdToCatalogId_.clear();
	workloadSubscriptionsActive_ = false;
	// Drop coordinator (poll scheduler + subscription routes) before segment sinks are destroyed.
	coordinator_.reset();
	if (overlay_ != nullptr) {
		overlay_->SetPresenterPid(0);
	}
	measurementSegment_.reset();
	sessionIpcListener_.Frame().Arbiter().Clear();
}

void CaptureSessionWorkload::ResetForNextGame()
{
	Teardown();
	lockedIdentitySnapshot_.reset();
	frameExportColumns_ = loadoutPlan_.frameExportColumns;
	sessionGpuId_ = loadoutPlan_.sessionGpuId;
}

void CaptureSessionWorkload::SnapshotLockedWorkloadIdentity()
{
	LockedWorkloadIdentity identity{};
	if (const auto commValue = QueryStaticStream("#workload_name", std::nullopt)) {
		if (const auto comm = StaticStringMeasurement_(*commValue)) {
			identity.comm = *comm;
		}
	}
	if (const auto appIdValue = QueryStaticStream("#steam_app_id", std::nullopt)) {
		identity.steamAppId = StaticAppIdMeasurement_(*appIdValue);
	}
	if (const auto appNameValue = QueryStaticStream("#steam_app_name", std::nullopt)) {
		if (const auto appName = StaticStringMeasurement_(*appNameValue)) {
			identity.steamAppName = *appName;
		}
	}
	lockedIdentitySnapshot_ = std::move(identity);
}

void CaptureSessionWorkload::OnPresenterLocked()
{
	MaterializeLockedWorkloadStaticExports_();
	if (measurementSegment_ && measurementSegment_->RecordingEnabled()) {
		RefreshStaticExportSeeds(*this, *measurementSegment_, true);
	}
}

const std::optional<LockedWorkloadIdentity>& CaptureSessionWorkload::LockedWorkloadIdentitySnapshot() const
{
	return lockedIdentitySnapshot_;
}

std::optional<int> CaptureSessionWorkload::LockedPresenterPid() const
{
	return sessionIpcListener_.Frame().LockedPresenterPid();
}

std::optional<int> CaptureSessionWorkload::PresentingWorkloadPid() const { return WorkloadPidFromStaticQuery_(*this); }

void CaptureSessionWorkload::WithPresentIngestPaused(const std::function<void()>& body)
{
	if (!coordinator_) {
		body();
		return;
	}
	coordinator_->WithPresentIngestPaused(body);
}

std::optional<msr::StreamPayload> CaptureSessionWorkload::QueryStaticStream(
	const std::string_view catalogId, const std::optional<msr::LogicalDeviceId> logicalDeviceId) const
{
	if (!coordinator_) {
		return std::nullopt;
	}
	return coordinator_->QueryStaticStream(catalogId, logicalDeviceId);
}

bool CaptureSessionWorkload::IsPresenterProcessRunning_() const
{
	const std::optional<int> workloadPid = WorkloadPidFromStaticQuery_(*this);
	if (!workloadPid || *workloadPid <= 0) {
		return false;
	}
	return kill(*workloadPid, 0) == 0;
}

void CaptureSessionWorkload::ApplyEpisodeAutokillIfConfigured_(const pid_t supervisorPid, const bool endedBySighup,
															   const bool autokillAfterEpisode,
															   CaptureWorkloadEpisodeOutcome& outcome)
{
	if (!autokillAfterEpisode) {
		return;
	}
	if (endedBySighup) {
		if (IsPresenterProcessRunning_()) {
			if (const auto workloadPid = WorkloadPidFromStaticQuery_(*this)) {
				AutokillPresentWorkload(*workloadPid, supervisorPid);
				outcome.workloadAutokilled = true;
			}
		}
		outcome.endedBySighup = true;
	} else if (config_.runOptions.autoKillPresentTarget && IsPresenterProcessRunning_()) {
		if (const auto workloadPid = WorkloadPidFromStaticQuery_(*this)) {
			AutokillPresentWorkload(*workloadPid, supervisorPid);
			outcome.workloadAutokilled = true;
		}
	}
	if (outcome.workloadAutokilled) {
		for (int slice = 0; slice < kPresenterDrainMaxSlices && IsPresenterProcessRunning_(); ++slice) {
			SleepMs(cap::kPollSliceMs);
		}
	}
}

// Blocks on the main thread until one workload episode completes. Controllers deliver timing and toggles by
// calling ICaptureControllable on CaptureSession, which enqueues SegmentBoundary / TerminateWorkload into the
// shared SessionControlWaiter; this function is the consumer during an active episode.
//
// Recording model (same loop for all modes):
//   - SegmentBoundary while idle → BeginRecording (open segment).
//   - SegmentBoundary while recording + toggle mode → finalize segment, stay in episode.
//   - SegmentBoundary while recording + continuous (non-toggle) → finalize and end episode (timed stop uses this).
//   - TimedCaptureController issues the first boundary after optional delay to start continuous capture.
//
// numberedSegmentIndex: when non-null (toggle modes), each finalized segment gets an incrementing CSV suffix.
//
// Episode policy is derived from config_ (multi vs direct, toggle vs continuous); callers only pass supervisorPid.
CaptureWorkloadEpisodeOutcome CaptureSessionWorkload::RunEpisode(const pid_t supervisorPid,
																 unsigned* const numberedSegmentIndex)
{
	CaptureWorkloadEpisodeOutcome outcome{};
	const SessionRunOptions& runOptions = config_.runOptions;
	const bool multi = config_.IsSupervisorMultiWorkload();
	const bool toggleSegments = config_.IsToggleMode();
	// Episodes track the presenting workload. The spawn/supervisor child (Proton, `steam`, …) may outlive the game;
	// only Steam `--steam` keeps that launcher across episodes. Supervisor exit still ends an episode when the
	// wrapper dies (spawn failure or launcher crash).
	const bool killSupervisorOnTimedLimit = !multi && !toggleSegments;
	const bool autokillWorkloadAfterEpisode = multi;
	const bool limitTimed = UsesTimedLimit_(runOptions);
	bool supervisorRunning = true;
	bool sighupTerminateRequested = false;
	bool recording = false;
	bool keepRunning = true;
	int64_t segmentStartNs = util::MonotonicNowNs();

	if (!measurementSegment_) {
		// Reused across toggle segments within one workload; ResetForNextGame destroys it on multi rotation.
		measurementSegment_ = std::make_unique<CaptureSessionSegment>();
	}
	CaptureSessionSegment& segment = *measurementSegment_;

	const auto finalizeSegment = [&](const int64_t endNs) {
		// Numbered CSV suffix only for toggle modes that pass numberedSegmentIndex from the session driver.
		std::optional<unsigned> index;
		if (toggleSegments && numberedSegmentIndex != nullptr) {
			index = ++*numberedSegmentIndex;
		}
		const std::size_t frames = segment.FinalizeAndWrite(*this, config_, segmentStartNs, endNs, index);
		outcome.frameCount += frames;
		if (toggleSegments) {
			spdlog::info("capture segment finished: frame_records={}", frames);
		} else {
			spdlog::info("capture episode finished: frame_records={}", frames);
		}
		recording = false;
	};

	const auto openSegment = [&](const int64_t nowNs) {
		recording = true;
		segmentStartNs = nowNs;
		segment.BeginRecording(*this);
		if (toggleSegments) {
			spdlog::info("capture segment: recording started");
		}
		// Notifies TimedCaptureController so --duration counts from first frame, not lock-on.
		for (ICaptureController* controller : episodeControllers_) {
			controller->OnRecordingStarted(nowNs);
		}
	};

	const auto applySegmentBoundary = [&](const int64_t nowNs) {
		if (!recording) {
			// First boundary (toggle, or TimedCaptureController after delay) opens the segment.
			openSegment(nowNs);
			return;
		}
		if (toggleSegments) {
			// Close current segment; episode continues until presenter exit, session shutdown, or launcher crash.
			finalizeSegment(nowNs);
			spdlog::info("capture segment: recording stopped (idle until next boundary)");
			return;
		}
		// Continuous capture: TimedCaptureController's second boundary ends the episode.
		spdlog::info("capture episode: segment boundary reached");
		finalizeSegment(nowNs);
	};

	// Wrapper may exit before subscriptions if spawn fails or argv is wrong.
	if (control_.PollSupervisorExit() == cap::CaptureControlEvent::SupervisorExit) {
		outcome.supervisorExitCode = control_.SupervisorExitCode();
		return outcome;
	}
	// Wires stream coordinator routes into segment frame/summary sinks (once per workload lifetime).
	ApplyLoadoutSubscriptions(segment);

	enum class StopReason_
	{
		SegmentBoundary,
		SupervisorExit,
		PresenterExit,
	};
	auto stopReason = StopReason_::PresenterExit;

	while (keepRunning) {
		const cap::CaptureControlEvent control = control_.WaitForEvent(chro::milliseconds(cap::kPollSliceMs));
		const int64_t nowNs = util::MonotonicNowNs();
		if (control == cap::CaptureControlEvent::TerminateWorkload) {
			// Multi: SIGHUP ends active game episode. Direct: may accompany TerminateSession.
			sighupTerminateRequested = true;
			stopReason = StopReason_::PresenterExit;
			keepRunning = false;
		} else if (control == cap::CaptureControlEvent::SegmentBoundary) {
			const bool wasRecording = recording;
			applySegmentBoundary(nowNs);
			if (!toggleSegments && wasRecording) {
				stopReason = StopReason_::SegmentBoundary;
				keepRunning = false;
			}
		} else if (control == cap::CaptureControlEvent::SupervisorExit) {
			supervisorRunning = false;
			stopReason = StopReason_::SupervisorExit;
			outcome.supervisorExitCode = control_.SupervisorExitCode();
			keepRunning = false;
		} else if (control == cap::CaptureControlEvent::Shutdown) {
			stopReason = StopReason_::PresenterExit;
			keepRunning = false;
		}
		if (keepRunning) {
			const std::optional<int> workloadPid = WorkloadPidFromStaticQuery_(*this);
			if (overlay_ != nullptr && workloadPid && *workloadPid > 0) {
				overlay_->SetPresenterPid((uint32_t)*workloadPid);
			}
			if (cap::KnownPresenterProcessExited(workloadPid)) {
				stopReason = StopReason_::PresenterExit;
				keepRunning = false;
			}
		}
	}

	if (recording) {
		// Supervisor exited or TerminateWorkload while segment was open — write partial window.
		finalizeSegment(util::MonotonicNowNs());
	}

	if (killSupervisorOnTimedLimit && limitTimed && stopReason == StopReason_::SegmentBoundary) {
		if (const std::optional<int> workloadPid = PresentingWorkloadPid()) {
			spdlog::info("capture stop time reached; stopping presenter pid={}", *workloadPid);
			AutokillPresentWorkload(*workloadPid, supervisorPid);
		} else if (supervisorRunning) {
			spdlog::info("capture stop time reached; no presenter pid, ending supervisor pid={}", supervisorPid);
			if (const std::optional<int> exitCode = cap::TerminateSupervisorIfRunning(supervisorPid)) {
				outcome.supervisorExitCode = exitCode;
			}
		}
	}

	if (control_.IsShutdownPending()) {
		if (const std::optional<int> workloadPid = PresentingWorkloadPid();
			workloadPid && IsPresenterProcessRunning_()) {
			AutokillPresentWorkload(*workloadPid, supervisorPid);
			outcome.workloadAutokilled = true;
		}
	}

	outcome.endedBySighup = sighupTerminateRequested;
	// Steam multi: optional SIGTERM to game after SIGHUP or end of episode when configured.
	ApplyEpisodeAutokillIfConfigured_(supervisorPid, sighupTerminateRequested, autokillWorkloadAfterEpisode, outcome);
	return outcome;
}
} // namespace pmon::lin::ses
