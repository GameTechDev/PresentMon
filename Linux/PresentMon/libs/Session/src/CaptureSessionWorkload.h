// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include "CaptureSessionSegment.h"
#include "ICaptureController.h"
#include "SegmentIpcEvent.h"
#include "SessionControlWaiter.h"
#include "SessionWorkloadIdentity.h"
#include "SessionIpcListener.h"

#include <Session/CaptureSessionConfig.h>
#include <Session/SessionLoadout.h>

#include <sys/types.h>

#include <Measurement/StreamCoordinator.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace pmon::lin::ses {
/// Control-plane outcome of one workload episode (no capture payload).
struct CaptureWorkloadEpisodeOutcome
{
	std::size_t frameCount = 0;
	bool endedBySighup = false;
	bool workloadAutokilled = false;
	std::optional<int> supervisorExitCode;
};

/// One supervised or direct child workload within a capture session.
class CaptureSessionWorkload
{
public:
	/// `sessionIpcListener` must outlive the workload.
	CaptureSessionWorkload(SessionIpcListener& sessionIpcListener, const SessionLoadout& loadoutPlan,
						   const CaptureSessionConfig& config, cap::SessionControlWaiter& control);

	void SetEpisodeCaptureControllers(std::span<ICaptureController* const> controllers);

	void ApplyLoadoutSubscriptions(CaptureSessionSegment& segment);
	/// Runs \p body with present ingest paused (see StreamCoordinator::WithPresentIngestPaused); runs it directly
	/// when no coordinator exists yet.
	void WithPresentIngestPaused(const std::function<void()>& body);
	void Teardown();
	void ResetForNextGame();
	void SnapshotLockedWorkloadIdentity();
	void OnPresenterLocked();

	[[nodiscard]] bool WorkloadSubscriptionsActive() const { return workloadSubscriptionsActive_; }
	[[nodiscard]] const std::optional<LockedWorkloadIdentity>& LockedWorkloadIdentitySnapshot() const;
	[[nodiscard]] std::optional<int> LockedPresenterPid() const;
	[[nodiscard]] std::optional<int> PresentingWorkloadPid() const;
	[[nodiscard]] std::optional<pmon::lin::msr::StreamPayload> QueryStaticStream(
		std::string_view catalogId,
		std::optional<pmon::lin::msr::LogicalDeviceId> logicalDeviceId = std::nullopt) const;
	[[nodiscard]] const std::vector<SessionLoadout::FrameExportColumn>& FrameExportColumns() const
	{
		return frameExportColumns_;
	}

	[[nodiscard]] CaptureWorkloadEpisodeOutcome RunEpisode(pid_t supervisorPid,
														   unsigned* numberedSegmentIndex = nullptr);

	/// Builds the segment.ipc event for the interval since the previous call (or workload creation), then starts
	/// the next interval. The interval spans warmup, pre-lock traffic, and gaps between toggled segments, so every
	/// recorder counter change lands in exactly one event; the backlog peak restarts with the interval.
	[[nodiscard]] SegmentIpcEvent CloseIpcInterval(std::optional<unsigned> segmentIndex, std::size_t framesWritten,
												   double wallSeconds);

	CaptureSessionWorkload(const CaptureSessionWorkload&) = delete;
	CaptureSessionWorkload& operator=(const CaptureSessionWorkload&) = delete;
	CaptureSessionWorkload(CaptureSessionWorkload&&) noexcept = delete;
	CaptureSessionWorkload& operator=(CaptureSessionWorkload&&) noexcept = delete;
	~CaptureSessionWorkload() = default;
private:
	[[nodiscard]] bool IsPresenterProcessRunning_() const;
	void EnsureMeasurementCoordinator_();
	void MaterializeLockedWorkloadStaticExports_();
	void ApplyEpisodeAutokillIfConfigured_(pid_t supervisorPid, bool endedBySighup, bool autokillAfterEpisode,
										   CaptureWorkloadEpisodeOutcome& outcome);

	/// Session IPC endpoint (Frame channel: present source and presenter arbiter).
	SessionIpcListener& sessionIpcListener_;
	SessionLoadout loadoutPlan_;
	const CaptureSessionConfig& config_;
	cap::SessionControlWaiter& control_;
	/// Overlay channel (owned by `sessionIpcListener_`; null without --overlay).
	ovl::OverlayRecorder* overlay_;
	std::unique_ptr<pmon::lin::msr::StreamCoordinator> coordinator_;
	std::unique_ptr<CaptureSessionSegment> measurementSegment_;
	std::unordered_map<std::uint32_t, std::string> streamIdToCatalogId_;
	std::vector<SessionLoadout::FrameExportColumn> frameExportColumns_;
	std::optional<pmon::lin::msr::LogicalDeviceId> sessionGpuId_;
	std::optional<LockedWorkloadIdentity> lockedIdentitySnapshot_;
	bool workloadSubscriptionsActive_ = false;
	std::span<ICaptureController* const> episodeControllers_{};
	/// Recorder IPC counters at the end of the previous interval; owned here because segments are recreated per game.
	SegmentIpcCounters ipcBaseline_{};
};
} // namespace pmon::lin::ses
