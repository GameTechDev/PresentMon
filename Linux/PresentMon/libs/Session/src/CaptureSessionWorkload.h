// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include "CaptureSessionSegment.h"
#include "ICaptureController.h"
#include "SessionControlWaiter.h"
#include "SessionWorkloadIdentity.h"

#include <Session/CaptureSessionConfig.h>
#include <Session/SessionLoadout.h>
#include <VulkanLayerHost/VulkanCaptureHost.h>

#include <sys/types.h>

#include <Measurement/StreamCoordinator.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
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
	CaptureSessionWorkload(pmon::lin::vkp::VulkanCaptureHost& captureHost, const SessionLoadout& loadoutPlan,
						   const CaptureSessionConfig& config, cap::SessionControlWaiter& control);

	void SetEpisodeCaptureControllers(std::span<ICaptureController* const> controllers);

	void EnablePresentBasedWorkloadLockWithBlocklist();
	void ApplyLoadoutSubscriptions(CaptureSessionSegment& segment);
	void Teardown();
	void ResetForNextGame();
	void SnapshotLockedWorkloadIdentity();
	void OnPresenterLocked();

	[[nodiscard]] bool WorkloadSubscriptionsActive() const { return workloadSubscriptionsActive_; }
	[[nodiscard]] const std::optional<LockedWorkloadIdentity>& LockedWorkloadIdentitySnapshot() const;
	[[nodiscard]] std::optional<int> LockedPresenterPid() const;
	[[nodiscard]] std::optional<int> PresentingWorkloadPid() const;
	[[nodiscard]] std::optional<pmon::lin::msr::LogicalDeviceId> SessionGpuId() const { return sessionGpuId_; }
	[[nodiscard]] std::optional<pmon::lin::msr::StreamPayload> QueryStaticStream(
		std::string_view catalogId,
		std::optional<pmon::lin::msr::LogicalDeviceId> logicalDeviceId = std::nullopt) const;
	[[nodiscard]] const std::vector<SessionLoadout::FrameExportColumn>& FrameExportColumns() const
	{
		return frameExportColumns_;
	}

	[[nodiscard]] CaptureWorkloadEpisodeOutcome RunEpisode(pid_t supervisorPid,
														   unsigned* numberedSegmentIndex = nullptr);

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

	pmon::lin::vkp::VulkanCaptureHost& captureHost_;
	SessionLoadout loadoutPlan_;
	const CaptureSessionConfig& config_;
	cap::SessionControlWaiter& control_;
	std::unique_ptr<pmon::lin::msr::StreamCoordinator> coordinator_;
	std::unique_ptr<CaptureSessionSegment> measurementSegment_;
	std::unordered_map<std::uint32_t, std::string> streamIdToCatalogId_;
	std::vector<SessionLoadout::FrameExportColumn> frameExportColumns_;
	std::optional<LockedWorkloadIdentity> lockedIdentitySnapshot_;
	std::optional<pmon::lin::msr::LogicalDeviceId> sessionGpuId_;
	bool workloadSubscriptionsActive_ = false;
	std::span<ICaptureController* const> episodeControllers_{};
};
} // namespace pmon::lin::ses
