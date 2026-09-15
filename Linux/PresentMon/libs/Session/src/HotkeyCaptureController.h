// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include "ICaptureController.h"
#include "SessionHotkeyListener.h"

#include <Session/CaptureSessionConfig.h>

#include <atomic>
#include <optional>
#include <stop_token>
#include <thread>

namespace pmon::lin::ses {
class HotkeyCaptureController : public ICaptureController
{
public:
	explicit HotkeyCaptureController(const CaptureSessionConfig& config);
	~HotkeyCaptureController() override;

	void Bind(ICaptureControllable& target) override;
	void Start() override;
	void RequestStop() override;
	void Join() override;

	HotkeyCaptureController(const HotkeyCaptureController&) = delete;
	HotkeyCaptureController& operator=(const HotkeyCaptureController&) = delete;
	HotkeyCaptureController(HotkeyCaptureController&&) noexcept = delete;
	HotkeyCaptureController& operator=(HotkeyCaptureController&&) noexcept = delete;
private:
	void ThreadMain_(std::stop_token stopToken);

	std::unique_ptr<SessionHotkeyListener> listener_;
	ICaptureControllable* target_ = nullptr;
	std::atomic<bool> stopRequested_{false};
	std::optional<std::jthread> thread_;
};
} // namespace pmon::lin::ses
