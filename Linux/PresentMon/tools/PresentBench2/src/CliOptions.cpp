// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <PresentBench2/CliOptions.h>

#include <stdexcept>
#include <string>

namespace pmon::lin::pb2::cli {
WsiBackend ParseWsiToken(const std::string& token)
{
	if (token == "auto") {
		return WsiBackend::Auto;
	}
	if (token == "wayland") {
		return WsiBackend::Wayland;
	}
	if (token == "xcb") {
		return WsiBackend::Xcb;
	}
	throw std::invalid_argument("invalid --wsi value (expected auto|wayland|xcb)");
}

VkPresentMode ParsePresentModeToken(const std::string& token)
{
	if (token == "immediate") {
		return VkPresentMode::ImmediateKhr;
	}
	if (token == "mailbox") {
		return VkPresentMode::MailboxKhr;
	}
	if (token == "fifo") {
		return VkPresentMode::FifoKhr;
	}
	if (token == "fifo-relaxed") {
		return VkPresentMode::FifoRelaxedKhr;
	}
	throw std::invalid_argument("invalid --vk-mode value (expected immediate|mailbox|fifo|fifo-relaxed)");
}

BenchConfig Options::ToConfig() const
{
	BenchConfig cfg{};
	cfg.wsi = ParseWsiToken(*wsi);
	if (device) {
		cfg.deviceIndex = *device;
	}
	cfg.enableValidationLayer = (bool)enableValidationLayer;
	cfg.logPath = *log;
	cfg.frameSleepMs = *frameSleep;
	cfg.coarseFrameWait = (bool)coarseFrameWait;
	if (*frameCount > 0) {
		cfg.frameCount = *frameCount;
	}
	if (*durationS > 0.0) {
		cfg.durationSeconds = *durationS;
	}
	cfg.framesInFlight = *framesInFlight;
	cfg.swap.width = *width;
	cfg.swap.height = *height;
	cfg.swap.bufferCount = *bufferCount;
	cfg.swap.vkMode = ParsePresentModeToken(*vkMode);
	cfg.workload.clearsPerFrame = *clearsPerFrame;
	cfg.workload.cpuBusyMs = *cpuBusyMs;
	cfg.workload.gpuLoad = *gpuLoad;
	cfg.describeCapabilities = (bool)describeCapabilities;
	cfg.enableStdioControl = (bool)enableStdioControl;
	cfg.resultJsonPath = *resultJson;
	return cfg;
}
} // namespace pmon::lin::pb2::cli
