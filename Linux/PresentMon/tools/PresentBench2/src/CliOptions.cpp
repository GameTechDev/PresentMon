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
	cfg.spikePeriodMs = *spikePeriodMs;
	cfg.spikeFrameMs = *spikeFrameMs;
	if ((cfg.spikePeriodMs == 0) != (cfg.spikeFrameMs == 0)) {
		throw std::invalid_argument("--spike-period-ms and --spike-ms must be set together");
	}
	if (cfg.spikePeriodMs > 0) {
		if (cfg.frameSleepMs == 0) {
			throw std::invalid_argument("--spike-ms requires --frame-sleep greater than 0");
		}
		if (cfg.spikeFrameMs <= cfg.frameSleepMs) {
			throw std::invalid_argument("--spike-ms must exceed --frame-sleep");
		}
		if (cfg.spikePeriodMs <= cfg.spikeFrameMs) {
			throw std::invalid_argument("--spike-period-ms must exceed --spike-ms");
		}
	}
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
	if (*submissions > *drawCalls) {
		throw std::invalid_argument(
			"--submissions must not exceed --draw-calls (each submission holds at least one draw)");
	}
	cfg.workload.drawCalls = *drawCalls;
	cfg.workload.submissions = *submissions;
	cfg.describeCapabilities = (bool)describeCapabilities;
	cfg.enableStdioControl = (bool)enableStdioControl;
	cfg.resultJsonPath = *resultJson;
	return cfg;
}
} // namespace pmon::lin::pb2::cli
