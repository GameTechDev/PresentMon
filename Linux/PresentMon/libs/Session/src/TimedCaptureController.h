// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include "ICaptureController.h"

#include <Session/CaptureSessionConfig.h>

#include <atomic>
#include <cstdint>
#include <optional>
#include <stop_token>
#include <thread>

namespace pmon::lin::ses {
/// Arms recording start (optional delay) and {@link SessionRunOptions::durationSeconds} / {@link stopSeconds} limits
/// after presenter lock-on.
class TimedCaptureController : public ICaptureController
{
public:
	explicit TimedCaptureController(const CaptureSessionConfig& config);
	~TimedCaptureController() override;

	void Bind(ICaptureControllable& target) override;
	void Start() override;
	void RequestStop() override;
	void Join() override;
	void OnPresenterLocked(int64_t lockOnMonotonicNs) override;
	void OnRecordingStarted(int64_t recordingStartMonotonicNs) override;

	TimedCaptureController(const TimedCaptureController&) = delete;
	TimedCaptureController& operator=(const TimedCaptureController&) = delete;
	TimedCaptureController(TimedCaptureController&&) noexcept = delete;
	TimedCaptureController& operator=(TimedCaptureController&&) noexcept = delete;
private:
	void EpisodeThreadMain_(std::stop_token stopToken);
	[[nodiscard]] bool TimedLimitReached_(int64_t lockOnNs, int64_t recordingStartNs, int64_t nowNs) const;

	const CaptureSessionConfig& config_;
	ICaptureControllable* target_ = nullptr;
	std::atomic<bool> stopRequested_{false};
	std::atomic<int64_t> lockOnNs_{-1};
	std::atomic<int64_t> recordingStartNs_{-1};
	std::optional<std::jthread> episodeThread_;
};
} // namespace pmon::lin::ses
