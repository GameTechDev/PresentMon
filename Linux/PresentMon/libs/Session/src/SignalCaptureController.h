// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include "ICaptureController.h"

#include <Session/CaptureSessionConfig.h>

#include <atomic>
#include <memory>
#include <optional>
#include <stop_token>
#include <thread>

namespace pmon::lin::ses {
enum class SessionHangupPolicy
{
	EndCaptureSession,
	TerminateActiveWorkload,
	IgnoreWhenNoActiveWorkload,
};

/// SIGINT handler + signalfd poll (SIGHUP always; SIGUSR1 when signal-toggle mode). Enqueues via {@link
/// ICaptureControllable}.
class SignalCaptureController : public ICaptureController
{
public:
	explicit SignalCaptureController(const CaptureSessionConfig& config);
	~SignalCaptureController() override;

	void Bind(ICaptureControllable& target) override;
	void Start() override;
	void RequestStop() override;
	void Join() override;

	SignalCaptureController(const SignalCaptureController&) = delete;
	SignalCaptureController& operator=(const SignalCaptureController&) = delete;
	SignalCaptureController(SignalCaptureController&&) noexcept = delete;
	SignalCaptureController& operator=(SignalCaptureController&&) noexcept = delete;
private:
	struct SignalfdHub_;
	void PumpHangup_(SessionHangupPolicy policy);
	void ThreadMain_(std::stop_token stopToken);

	const CaptureSessionConfig& config_;
	ICaptureControllable* target_ = nullptr;
	std::unique_ptr<SignalfdHub_> signalfd_;
	std::atomic<bool> stopRequested_{false};
	std::optional<std::jthread> thread_;
};
} // namespace pmon::lin::ses
