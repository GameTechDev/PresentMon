// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "HotkeyCaptureController.h"

#include "ICaptureControllable.h"

#include "SessionCaptureInternal.h"

#include "SessionHotkeyListener.h"

#include <poll.h>
#include <spdlog/spdlog.h>

#include <chrono>
#include <thread>
#include <vector>

namespace cap = pmon::lin::ses::cap;

namespace pmon::lin::ses {
HotkeyCaptureController::HotkeyCaptureController(const CaptureSessionConfig& config)
{
	const std::string spec = config.runOptions.hotkeyBindingSpec && !config.runOptions.hotkeyBindingSpec->empty()
								 ? *config.runOptions.hotkeyBindingSpec
								 : "ctrl+shift+c";
	const auto binding = SessionHotkeyListener::Binding::Parse(spec);
	if (!binding) {
		spdlog::error("hotkey controller: invalid combo '{}'", spec);
		return;
	}
	std::string errorMessage;
	std::optional<SessionHotkeyListener> created = SessionHotkeyListener::Create(*binding, errorMessage);
	if (!created) {
		spdlog::error("hotkey controller: {}", errorMessage);
		return;
	}
	listener_ = std::make_unique<SessionHotkeyListener>(std::move(*created));
}

HotkeyCaptureController::~HotkeyCaptureController() { Join(); }

void HotkeyCaptureController::Bind(ICaptureControllable& target) { target_ = &target; }

void HotkeyCaptureController::Start()
{
	if (!listener_ || thread_.has_value()) {
		return;
	}
	stopRequested_.store(false);
	thread_ = std::jthread([this](std::stop_token stopToken) { ThreadMain_(stopToken); });
}

void HotkeyCaptureController::RequestStop() { stopRequested_.store(true); }

void HotkeyCaptureController::Join()
{
	if (thread_.has_value()) {
		thread_->request_stop();
		thread_.reset();
	}
}

void HotkeyCaptureController::ThreadMain_(const std::stop_token stopToken)
{
	while (!stopToken.stop_requested() && !stopRequested_.load()) {
		if (!listener_) {
			std::this_thread::sleep_for(std::chrono::milliseconds(cap::kPollSliceMs));
			continue;
		}
		std::vector<pollfd> pollSet;
		for (const int fd : listener_->PollFds()) {
			pollSet.push_back(pollfd{.fd = fd, .events = POLLIN, .revents = 0});
		}
		if (pollSet.empty()) {
			std::this_thread::sleep_for(std::chrono::milliseconds(cap::kPollSliceMs));
			continue;
		}
		(void)poll(pollSet.data(), static_cast<nfds_t>(pollSet.size()), cap::kPollSliceMs);
		listener_->PumpEvents();
		if (listener_->ConsumeToggle() && target_ != nullptr) {
			target_->SegmentBoundary();
		}
	}
}
} // namespace pmon::lin::ses
