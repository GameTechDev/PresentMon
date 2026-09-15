// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "SignalCaptureController.h"

#include "ICaptureControllable.h"

#include "SessionCaptureInternal.h"

#include <poll.h>
#include <spdlog/spdlog.h>

#include <atomic>
#include <chrono>
#include <cerrno>
#include <csignal>
#include <cstring>
#include <signal.h>
#include <string>
#include <sys/signalfd.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace cap = pmon::lin::ses::cap;

namespace pmon::lin::ses {
namespace {
std::atomic<bool> gSigintShutdownRequested_{false};

void OnCaptureSigint_(int) { gSigintShutdownRequested_.store(true); }

void InstallCaptureSigintHandler_()
{
	gSigintShutdownRequested_.store(false);
	struct sigaction action{};
	action.sa_handler = OnCaptureSigint_;
	sigemptyset(&action.sa_mask);
	action.sa_flags = 0;
	(void)sigaction(SIGINT, &action, nullptr);
}

struct SignalfdChannel_
{
	int fd = -1;
	bool pending = false;

	SignalfdChannel_() = default;
	SignalfdChannel_(SignalfdChannel_&& other) noexcept
		: fd(other.fd)
		, pending(other.pending)
	{
		other.fd = -1;
	}
	SignalfdChannel_& operator=(SignalfdChannel_&& other) noexcept
	{
		if (this != &other) {
			if (fd >= 0) {
				close(fd);
			}
			fd = other.fd;
			pending = other.pending;
			other.fd = -1;
		}
		return *this;
	}
	SignalfdChannel_(const SignalfdChannel_&) = delete;
	SignalfdChannel_& operator=(const SignalfdChannel_&) = delete;
	~SignalfdChannel_()
	{
		if (fd >= 0) {
			close(fd);
		}
	}

	void PumpEvents(const int expectedSigno)
	{
		signalfd_siginfo info{};
		while (true) {
			const ssize_t n = read(fd, &info, sizeof(info));
			if (n != static_cast<ssize_t>(sizeof(info))) {
				break;
			}
			if (info.ssi_signo == static_cast<uint32_t>(expectedSigno)) {
				pending = true;
			}
		}
	}

	[[nodiscard]] bool ConsumePending()
	{
		if (!pending) {
			return false;
		}
		pending = false;
		return true;
	}
};

[[nodiscard]] std::optional<SignalfdChannel_> CreateSighupSignalfd_(std::string& errorMessage)
{
	sigset_t mask{};
	sigemptyset(&mask);
	sigaddset(&mask, SIGHUP);
	if (pthread_sigmask(SIG_BLOCK, &mask, nullptr) != 0) {
		errorMessage = std::string{"pthread_sigmask(SIGHUP) failed: "} + std::strerror(errno);
		return std::nullopt;
	}

	SignalfdChannel_ channel;
	channel.fd = signalfd(-1, &mask, SFD_NONBLOCK | SFD_CLOEXEC);
	if (channel.fd < 0) {
		errorMessage = std::string{"signalfd(SIGHUP) failed: "} + std::strerror(errno);
		return std::nullopt;
	}
	return channel;
}

[[nodiscard]] std::optional<SignalfdChannel_> CreateToggleSignalfd_(std::string& errorMessage)
{
	sigset_t mask{};
	sigemptyset(&mask);
	sigaddset(&mask, SIGUSR1);
	if (sigprocmask(SIG_BLOCK, &mask, nullptr) != 0) {
		errorMessage = std::string{"sigprocmask(SIGUSR1) failed: "} + std::strerror(errno);
		return std::nullopt;
	}

	SignalfdChannel_ channel;
	channel.fd = signalfd(-1, &mask, SFD_NONBLOCK | SFD_CLOEXEC);
	if (channel.fd < 0) {
		errorMessage = std::string{"signalfd failed: "} + std::strerror(errno);
		return std::nullopt;
	}
	return channel;
}
} // namespace

struct SignalCaptureController::SignalfdHub_
{
	std::optional<SignalfdChannel_> sighup;
	std::optional<SignalfdChannel_> toggle;
};

SignalCaptureController::SignalCaptureController(const CaptureSessionConfig& config)
	: config_(config)
{
	signalfd_ = std::make_unique<SignalfdHub_>();
	std::string sighupError;
	signalfd_->sighup = CreateSighupSignalfd_(sighupError);
	if (!signalfd_->sighup) {
		spdlog::error("signal controller: {}", sighupError);
	}
	if (config.runOptions.timingControl == SessionTimingControl::SignalToggle) {
		std::string toggleError;
		signalfd_->toggle = CreateToggleSignalfd_(toggleError);
		if (!signalfd_->toggle) {
			spdlog::error("signal controller: {}", toggleError);
		}
	}
}

SignalCaptureController::~SignalCaptureController() { Join(); }

void SignalCaptureController::Bind(ICaptureControllable& target) { target_ = &target; }

void SignalCaptureController::Start()
{
	if (!signalfd_->sighup.has_value() || thread_.has_value()) {
		return;
	}
	InstallCaptureSigintHandler_();
	stopRequested_.store(false);
	thread_ = std::jthread([this](std::stop_token stopToken) { ThreadMain_(stopToken); });
}

void SignalCaptureController::RequestStop() { stopRequested_.store(true); }

void SignalCaptureController::Join()
{
	if (thread_.has_value()) {
		thread_->request_stop();
		thread_.reset();
	}
}

void SignalCaptureController::PumpHangup_(const SessionHangupPolicy policy)
{
	if (!signalfd_->sighup.has_value() || !signalfd_->sighup->ConsumePending()) {
		return;
	}
	if (target_ == nullptr) {
		return;
	}
	if (policy == SessionHangupPolicy::EndCaptureSession) {
		if (config_.runOptions.durationSeconds || config_.runOptions.stopSeconds) {
			return;
		}
		target_->TerminateSession();
		return;
	}
	if (policy == SessionHangupPolicy::TerminateActiveWorkload) {
		target_->TerminateWorkload();
		return;
	}
}

void SignalCaptureController::ThreadMain_(const std::stop_token stopToken)
{
	const SessionHangupPolicy hangupPolicy = config_.IsSupervisorMultiWorkload()
												 ? SessionHangupPolicy::TerminateActiveWorkload
												 : SessionHangupPolicy::EndCaptureSession;
	while (!stopToken.stop_requested() && !stopRequested_.load()) {
		std::vector<pollfd> pollSet;
		if (signalfd_->toggle.has_value()) {
			pollSet.push_back(pollfd{.fd = signalfd_->toggle->fd, .events = POLLIN, .revents = 0});
		}
		if (signalfd_->sighup.has_value()) {
			pollSet.push_back(pollfd{.fd = signalfd_->sighup->fd, .events = POLLIN, .revents = 0});
		}
		if (pollSet.empty()) {
			std::this_thread::sleep_for(std::chrono::milliseconds(cap::kPollSliceMs));
		} else {
			(void)poll(pollSet.data(), static_cast<nfds_t>(pollSet.size()), cap::kPollSliceMs);
		}
		if (signalfd_->toggle.has_value()) {
			signalfd_->toggle->PumpEvents(SIGUSR1);
			if (signalfd_->toggle->ConsumePending() && target_ != nullptr) {
				target_->SegmentBoundary();
			}
		}
		if (signalfd_->sighup.has_value()) {
			signalfd_->sighup->PumpEvents(SIGHUP);
		}
		PumpHangup_(hangupPolicy);
		if (gSigintShutdownRequested_.exchange(false) && target_ != nullptr) {
			target_->TerminateSession();
		}
	}
}
} // namespace pmon::lin::ses
