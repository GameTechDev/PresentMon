// Copyright (C) 2022-2023 Intel Corporation
// SPDX-License-Identifier: MIT
#include "PresentMon.h"

#include "CliOptions.h"
#include "Logging.h"
#include "..\CommonUtilities\str\String.h"
#include "RealtimePresentMonSession.h"
#include "MockPresentMonSession.h"
#include "../ControlLib/TelemetryCoordinator.h"
#include "LogSetup.h"
#include <VersionHelpers.h>
#include <shlwapi.h>
#include <psapi.h>
#include <span>
#include "../CommonUtilities/win/Privileges.h"

PresentMon::PresentMon(svc::FrameBroadcaster& broadcaster,
	bool isRealtime)
	:
	broadcaster_{ broadcaster },
	etwLogger_{ util::win::WeAreElevated() },
	isRealtime_{ isRealtime }
{
	if (isRealtime) {
		pSession_ = std::make_unique<RealtimePresentMonSession>(broadcaster);
	}
	else {
		pSession_ = std::make_unique<MockPresentMonSession>(broadcaster);
	}

	// idle working set trimming only applies to the realtime service
	if (isRealtime) {
		// auto-reset (synchronization) timer: a satisfied wait resets it
		if (auto hTimer = CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS)) {
			idleTrimTimer_ = util::win::Handle{ hTimer };
		}
		else {
			pmlog_warn("Failed creating idle trim timer; idle working set trim disabled").hr();
		}
	}
}

void PresentMon::NotifyIdleTransition()
{
	if (!idleTrimTimer_ || !IsIdle()) {
		return;
	}
	// negative = relative due time in 100ns units
	constexpr LONGLONG idleTrimDelaySeconds = 10;
	const LARGE_INTEGER dueTime{ .QuadPart = -idleTrimDelaySeconds * 10'000'000LL };
	// allow the system to coalesce this wake with others; exact timing is unimportant
	constexpr ULONG tolerableDelayMs = 2'000;
	if (!SetWaitableTimerEx(idleTrimTimer_, &dueTime, 0, nullptr, nullptr, nullptr, tolerableDelayMs)) {
		pmlog_warn("Failed arming idle trim timer").hr();
	}
}

bool PresentMon::IsTelemetryUse(const svc::MetricUse& use)
{
	return use.deviceId != ipc::kUniversalDeviceId &&
		!tel::TelemetryCoordinator::IsStaticMetric(use.metricId);
}

bool PresentMon::HasTelemetryUse(const DeviceMetricUsage& usage)
{
	return std::ranges::any_of(usage, [](const auto& entry) {
		return std::ranges::any_of(entry.second, IsTelemetryUse);
	});
}

bool PresentMon::HasActivity() const
{
	if (HasLiveTargets()) {
		return true;
	}
	const auto pUsage = GetDeviceMetricUsageSnapshot();
	return pUsage && HasTelemetryUse(*pUsage);
}

bool PresentMon::IsIdle() const
{
	return !telemetryResident_ && !HasActivity();
}

bool PresentMon::UpdatePeriodicLogFlushing()
{
	std::lock_guard lk{ logFlushMtx_ };
	const bool active = HasActivity();
	if (active == logFlushEnabled_) {
		return false;
	}
	logFlushEnabled_ = active;
	logsetup::SetPeriodicLogFlushingEnabled(active);
	return !active;
}

void PresentMon::TrimWorkingSetIfIdle()
{
	if (!IsIdle()) {
		// activity began after the timer was armed; the next idle transition re-arms it
		pmlog_dbg("Skipping idle working set trim: service is active");
		return;
	}
	const auto GetWorkingSetBytes = [] {
		PROCESS_MEMORY_COUNTERS counters{ .cb = sizeof(counters) };
		return GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters))
			? counters.WorkingSetSize : SIZE_T(0);
	};
	const auto before = GetWorkingSetBytes();
	// pages are not freed or decommitted: they leave the working set and fault back in on use
	if (!SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1)) {
		pmlog_warn("Failed trimming idle working set").hr();
		return;
	}
	++idleTrims_;
	const auto after = GetWorkingSetBytes();
	pmlog_info("Trimmed idle working set")
		.pmwatch(before)
		.pmwatch(after);
}

void PresentMon::SetTelemetryResident(bool resident)
{
	telemetryResident_ = resident;
	if (!resident) {
		NotifyIdleTransition();
	}
}

PresentMon::~PresentMon()
{
	pSession_->CheckTraceSessions(true);
	pmlog_dbg("PresentMon object destructor finishing");
}

PM_STATUS PresentMon::UpdateTracking(const std::unordered_set<uint32_t>& trackedPids)
{
	const auto status = pSession_->UpdateTracking(trackedPids);
	UpdatePeriodicLogFlushing();
	NotifyIdleTransition();
	return status;
}

void PresentMon::StartPlayback()
{
	if (auto pPlaybackSession = dynamic_cast<MockPresentMonSession*>(pSession_.get())) {
		pPlaybackSession->StartPlayback();
	}
	else {
		pmlog_error("Bad call to start playback on a non-playback session");
	}
}

void PresentMon::StopPlayback()
{
	if (auto pPlaybackSession = dynamic_cast<MockPresentMonSession*>(pSession_.get())) {
		pPlaybackSession->StopPlayback();
	}
	else {
		pmlog_error("Bad call to stop playback on a non-playback session");
	}
}

void PresentMon::CheckTraceSessions()
{
	pSession_->CheckTraceSessions(false);
}

void PresentMon::StopTraceSessions()
{
	pSession_->CheckTraceSessions(true);
}
