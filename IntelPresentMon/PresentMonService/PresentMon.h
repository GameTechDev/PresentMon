// Copyright (C) 2022-2023 Intel Corporation
// SPDX-License-Identifier: MIT
#pragma once
#include "PresentMonSession.h"
#include "EtwLogger.h"
#include "FrameBroadcaster.h"
#include "MetricUse.h"
#include "../CommonUtilities/win/Event.h"
#include "../Interprocess/source/SystemDeviceId.h"
#include <algorithm>
#include <memory>
#include <span>
#include <unordered_set>
#include <unordered_map>
#include <mutex>
#include <shared_mutex>
#include <source_location>
#include <utility>
#include <cstdint>
#include <optional>
#include <atomic>

using namespace pmon;

class PresentMon
{
public:
	using DeviceMetricUsage = svc::DeviceMetricUse;

	PresentMon(svc::FrameBroadcaster& broadcaster, bool isRealtime);
	~PresentMon();

	// Check the status of both ETW logfile and real time trace sessions.
	// When an ETW logfile has finished processing the associated
	// trace session must be destroyed to allow for other etl sessions
	// to be processed. In the case of real-time session if for some reason
	// there are zero active streams and a trace session is still active
	// clean it up.
	void CheckTraceSessions();
	// Force stop trace sessions
	void StopTraceSessions();
    PM_STATUS UpdateTracking(const std::unordered_set<uint32_t>& trackedPids);
	PM_STATUS SetGpuTelemetryPeriod(std::optional<uint32_t> telemetryPeriodRequestsMs)
	{
		return pSession_->SetGpuTelemetryPeriod(telemetryPeriodRequestsMs);
	}
	uint32_t GetGpuTelemetryPeriod()
	{
		// Only the real time trace sets GPU telemetry period
		return pSession_->GetGpuTelemetryPeriod();
	}
	PM_STATUS SetEtwFlushPeriod(std::optional<uint32_t> periodMs)
	{
		// Only the real time trace sets ETW flush period
		return pSession_->SetEtwFlushPeriod(periodMs);
	}
	std::optional<uint32_t> GetEtwFlushPeriod()
	{
		// Only the real time trace sets ETW flush period
		return pSession_->GetEtwFlushPeriod();
	}
	HANDLE GetStreamingStartHandle()
	{
		return pSession_->GetStreamingStartHandle();
	}
	HANDLE GetCheckTraceSessionsHandle() const
	{
		return pSession_->GetCheckTraceSessionsHandle();
	}
	bool HasLiveTargets() const
	{
		return pSession_->HasLiveTargets();
	}
	void FlushEvents()
	{
		pSession_->FlushEvents();
	}
	auto GetTestingStatus() const
	{
		auto status = pSession_->GetTestingStatus();
		status.telemetryCoordinatorReleases = telemetryCoordinatorReleases_;
		status.telemetryCoordinatorRebuilds = telemetryCoordinatorRebuilds_;
		status.idleTrims = idleTrims_;
		if (const auto releasable = telemetryCoordinatorReleasable_.load()) {
			status.telemetryCoordinatorReleasable = releasable == 1;
		}
		return status;
	}
	auto& GetEtwLogger()
	{
		return etwLogger_;
	}
	auto& GetBroadcaster()
	{
		return broadcaster_;
	}
	bool IsPlayback() const
	{
		return !isRealtime_;
	}
	bool CheckDeviceMetricUsage(std::optional<uint32_t> deviceId,
		std::optional<PM_METRIC> metricId = std::nullopt,
		std::optional<uint32_t> arrayIdx = std::nullopt) const
	{
		const auto usageData = metricDeviceUsage_.load(std::memory_order_acquire);
		if (!usageData) {
			return false;
		}

		const auto selectionMatches = [&](const std::unordered_set<svc::MetricUse>& selection) -> bool {
			if (!metricId) {
				// array index without metric is not a valid query form
				if (arrayIdx) {
					return false;
				}
				return !selection.empty();
			}
			for (const auto& metricUse : selection) {
				if (metricUse.metricId != *metricId) {
					continue;
				}
				if (!arrayIdx || metricUse.arrayIdx == *arrayIdx) {
					return true;
				}
			}
			return false;
		};

		if (deviceId) {
			if (auto it = usageData->find(*deviceId); it != usageData->end()) {
				return selectionMatches(it->second);
			}
			return false;
		}

		for (const auto& usageEntry : *usageData) {
			if (selectionMatches(usageEntry.second)) {
				return true;
			}
		}
		return false;
	}
	std::shared_ptr<const DeviceMetricUsage> GetDeviceMetricUsageSnapshot() const
	{
		return metricDeviceUsage_.load(std::memory_order_acquire);
	}
	// True if any metric in use needs the telemetry stack to be polled. Frame metrics are
	// reported under the universal device and are served from ETW, and static metrics are
	// populated to IPC once at startup, so neither counts.
	static bool HasTelemetryUse(const DeviceMetricUsage& usage);
	// True if this one metric use needs the telemetry stack to be polled (same rule as above).
	static bool IsTelemetryUse(const svc::MetricUse& use);
	void SetDeviceMetricUsage(std::shared_ptr<const DeviceMetricUsage> usage)
	{
		if (!usage) {
			usage = std::make_shared<DeviceMetricUsage>();
		}
		const bool noTelemetryUse = !HasTelemetryUse(*usage);
		metricDeviceUsage_.store(std::move(usage), std::memory_order_release);
		UpdatePeriodicLogFlushing();
		if (noTelemetryUse) {
			NotifyIdleTransition();
		}
		// keep shared lock now to prevent modification to event set while we are iterating it
		// if this were non-shared, it would cause the listeners to block immediately on wake
		std::shared_lock lk2{ deviceUsageEvtMtx_ };
		for (auto& kv : deviceUsageEvts_) {
			kv.second.Set();
		}
	}
	HANDLE GetDeviceUsageEvent(std::source_location loc = std::source_location::current()) const
	{
		const DeviceUsageEvtKey key{ loc.file_name(), (uint32_t)loc.line() };
		{
			std::shared_lock lk{ deviceUsageEvtMtx_ };
			if (auto it = deviceUsageEvts_.find(key); it != deviceUsageEvts_.end()) {
				return it->second.Get();
			}
		}
		// get non-shared lock for modification purposes (add new event)
		std::lock_guard lk2{ deviceUsageEvtMtx_ };
		auto it = deviceUsageEvts_.emplace(key, util::win::Event{ false, false }).first;
		return it->second.Get();
	}
	void StartPlayback();
	void StopPlayback();
	// Idle working set trim. The service is idle when nothing is tracked, no telemetry
	// metrics are in use, and the telemetry stack is unloaded. Whatever ends one of those
	// conditions calls NotifyIdleTransition(); if the service is now idle, a one-shot timer
	// is (re)armed, and when it fires the main thread calls TrimWorkingSetIfIdle(). Re-arming
	// pushes the deadline out, so bursts of activity collapse into a single trim, and the
	// trim always follows the last release of memory. No thread wakes periodically.
	// Handle is null for playback sessions or if the timer could not be created; trimming
	// is then disabled.
	void NotifyIdleTransition();
	HANDLE GetIdleTrimHandle() const
	{
		return idleTrimTimer_.Get();
	}
	bool IsIdle() const;
	void TrimWorkingSetIfIdle();
	// True if the service has work that needs periodic log flushing: a live target, or a
	// telemetry metric in use. Client-side tracked-pid records do not count, because a target
	// that exits without an untrack call leaves one behind.
	// Limitation: a target's exit is learned from kernel process ETW events. A non-elevated
	// service cannot enable that provider (ERROR_ACCESS_DENIED), so a target that exits without
	// an untrack call stays live there until the client untracks it.
	bool HasActivity() const;
	// Recomputes HasActivity() and applies it to periodic log flushing. UpdateTracking() and
	// SetDeviceMetricUsage() call this after changing the state, and the ETW flush loop calls it
	// when it notices the last live target is gone (an exit changes no tracking state itself).
	// The compute and the set are serialized, so a stale result cannot overwrite a newer one.
	// Returns true only when this call switched flushing from on to off, i.e. activity just
	// ended, so a caller that noticed the end of activity can follow up with NotifyIdleTransition().
	bool UpdatePeriodicLogFlushing();
	// Set by the telemetry thread while its telemetry coordinator is in use. Cleared when the
	// coordinator is released, or when it goes idle on a system where it must be kept loaded
	// (its pages are then trimmed with the rest of the working set). The service is not idle
	// while it is set.
	void SetTelemetryResident(bool resident);
	// Counted by the telemetry thread for the test-control status.
	void NoteTelemetryCoordinatorReleased() { ++telemetryCoordinatorReleases_; }
	void NoteTelemetryCoordinatorRebuilt() { ++telemetryCoordinatorRebuilds_; }
	void NoteTelemetryCoordinatorReleasable(bool releasable) { telemetryCoordinatorReleasable_ = releasable ? 1 : 2; }
private:
	svc::FrameBroadcaster& broadcaster_;
	svc::EtwLogger etwLogger_;
	std::unique_ptr<PresentMonSession> pSession_;
	bool isRealtime_ = true;
	std::atomic<std::shared_ptr<const DeviceMetricUsage>> metricDeviceUsage_{
		std::make_shared<DeviceMetricUsage>() };
	mutable std::shared_mutex deviceUsageEvtMtx_;
	using DeviceUsageEvtKey = std::pair<const char*, uint32_t>;
	mutable std::unordered_map<DeviceUsageEvtKey, util::win::Event> deviceUsageEvts_;
	util::win::Handle idleTrimTimer_;
	std::atomic<bool> telemetryResident_ = false;
	std::atomic<uint32_t> telemetryCoordinatorReleases_ = 0;
	std::atomic<uint32_t> telemetryCoordinatorRebuilds_ = 0;
	std::atomic<uint32_t> idleTrims_ = 0;
	// 0 = not yet known, 1 = releasable, 2 = must be kept
	std::atomic<uint8_t> telemetryCoordinatorReleasable_ = 0;
	// guards logFlushEnabled_ and serializes updates to periodic log flushing; the flusher
	// starts out disabled
	std::mutex logFlushMtx_;
	bool logFlushEnabled_ = false;
};
