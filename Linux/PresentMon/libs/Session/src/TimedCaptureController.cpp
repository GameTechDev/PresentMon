// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "TimedCaptureController.h"

#include "ICaptureControllable.h"

#include "SessionCaptureInternal.h"

#include <CommonUtilities/MonotonicClock.h>

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <thread>

namespace util = pmon::lin::util;
namespace cap = pmon::lin::ses::cap;
namespace chro = std::chrono;

namespace pmon::lin::ses {
namespace {
[[nodiscard]] int64_t SecondsToNs_(const double seconds) { return static_cast<int64_t>(seconds * 1'000'000'000.0); }

[[nodiscard]] bool UsesTimedLimit_(const SessionRunOptions& options)
{
	return options.durationSeconds.has_value() || options.stopSeconds.has_value();
}

[[nodiscard]] bool UsesRecordingDelay_(const SessionRunOptions& options)
{
	return options.delaySeconds.has_value() && *options.delaySeconds > 0.0;
}

void SleepUntilOrStop_(const std::stop_token stopToken, const int64_t deadlineNs)
{
	while (!stopToken.stop_requested()) {
		const int64_t nowNs = util::MonotonicNowNs();
		if (nowNs >= deadlineNs) {
			return;
		}
		const auto remainingMs = static_cast<int>((deadlineNs - nowNs) / 1'000'000LL);
		std::this_thread::sleep_for(chro::milliseconds(std::min(remainingMs, cap::kPollSliceMs)));
	}
}
} // namespace

TimedCaptureController::TimedCaptureController(const CaptureSessionConfig& config)
	: config_(config)
{}

TimedCaptureController::~TimedCaptureController() { Join(); }

void TimedCaptureController::Bind(ICaptureControllable& target) { target_ = &target; }

void TimedCaptureController::Start() {}

void TimedCaptureController::RequestStop() { stopRequested_.store(true); }

void TimedCaptureController::Join()
{
	if (episodeThread_.has_value()) {
		episodeThread_->request_stop();
		episodeThread_.reset();
	}
}

void TimedCaptureController::OnPresenterLocked(const int64_t lockOnMonotonicNs)
{
	if (cap::IsToggleTiming(config_.runOptions.timingControl)) {
		return;
	}
	if (episodeThread_.has_value()) {
		episodeThread_->request_stop();
		episodeThread_.reset();
	}
	lockOnNs_.store(lockOnMonotonicNs);
	recordingStartNs_.store(-1);
	stopRequested_.store(false);
	episodeThread_ = std::jthread([this](std::stop_token stopToken) { EpisodeThreadMain_(stopToken); });
}

void TimedCaptureController::OnRecordingStarted(const int64_t recordingStartMonotonicNs)
{
	recordingStartNs_.store(recordingStartMonotonicNs);
}

bool TimedCaptureController::TimedLimitReached_(const int64_t lockOnNs, const int64_t recordingStartNs,
												const int64_t nowNs) const
{
	const SessionRunOptions& options = config_.runOptions;
	if (options.stopSeconds.has_value()) {
		return nowNs >= lockOnNs + SecondsToNs_(*options.stopSeconds);
	}
	if (options.durationSeconds.has_value() && recordingStartNs >= 0) {
		return nowNs >= recordingStartNs + SecondsToNs_(*options.durationSeconds);
	}
	return false;
}

void TimedCaptureController::EpisodeThreadMain_(const std::stop_token stopToken)
{
	const int64_t lockOnNs = lockOnNs_.load();
	if (lockOnNs < 0 || target_ == nullptr) {
		return;
	}
	const SessionRunOptions& options = config_.runOptions;
	if (UsesRecordingDelay_(options)) {
		spdlog::info("timed capture controller: waiting delay_s={} after lock-on", *options.delaySeconds);
		const int64_t startDeadlineNs = lockOnNs + SecondsToNs_(*options.delaySeconds);
		SleepUntilOrStop_(stopToken, startDeadlineNs);
		if (stopToken.stop_requested() || stopRequested_.load()) {
			return;
		}
	}
	target_->SegmentBoundary();
	if (!UsesTimedLimit_(options)) {
		return;
	}
	while (!stopToken.stop_requested() && !stopRequested_.load()) {
		const int64_t nowNs = util::MonotonicNowNs();
		if (options.durationSeconds.has_value() && recordingStartNs_.load() < 0) {
			std::this_thread::sleep_for(chro::milliseconds(cap::kPollSliceMs));
			continue;
		}
		if (TimedLimitReached_(lockOnNs, recordingStartNs_.load(), nowNs)) {
			spdlog::info("timed capture controller: limit reached");
			target_->SegmentBoundary();
			return;
		}
		std::this_thread::sleep_for(chro::milliseconds(cap::kPollSliceMs));
	}
}
} // namespace pmon::lin::ses
