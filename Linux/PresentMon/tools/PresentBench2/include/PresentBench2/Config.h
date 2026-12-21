// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <cstdint>
#include <optional>
#include <string>

namespace pmon::lin::pb2 {
/// Window-system interface used to create the Vulkan surface.
enum class WsiBackend
{
	Auto,
	Wayland,
	Xcb,
};

/// Vulkan present mode selected via --vk-mode.
enum class VkPresentMode
{
	ImmediateKhr,
	MailboxKhr,
	FifoKhr,
	FifoRelaxedKhr,
};

/// Human-readable WSI name for status JSON and logs.
[[nodiscard]] constexpr const char* WsiName(WsiBackend wsi)
{
	switch (wsi) {
	case WsiBackend::Auto:
		return "auto";
	case WsiBackend::Wayland:
		return "wayland";
	case WsiBackend::Xcb:
		return "xcb";
	}
	return "unknown";
}

/// Human-readable present-mode name for status JSON and logs.
[[nodiscard]] constexpr const char* PresentModeName(VkPresentMode mode)
{
	switch (mode) {
	case VkPresentMode::ImmediateKhr:
		return "immediate";
	case VkPresentMode::MailboxKhr:
		return "mailbox";
	case VkPresentMode::FifoKhr:
		return "fifo";
	case VkPresentMode::FifoRelaxedKhr:
		return "fifo-relaxed";
	}
	return "unknown";
}

/// Swapchain creation parameters.
struct SwapChainConfig
{
	/// Desired client width in pixels.
	uint32_t width = 1280;
	/// Desired client height in pixels.
	uint32_t height = 720;
	/// Requested minImageCount (clamped to surface capabilities).
	uint32_t bufferCount = 3;
	/// Desired Vulkan present mode.
	VkPresentMode vkMode = VkPresentMode::ImmediateKhr;
};

/// Per-frame CPU/GPU workload knobs.
struct WorkloadConfig
{
	/// Color/depth clears submitted before the cube draw each frame.
	uint32_t clearsPerFrame = 1;
	/// Busy-spin milliseconds during simulation.
	uint32_t cpuBusyMs = 0;
	/// Fragment-shader busy-loop iterations (push constant); 0 disables.
	uint32_t gpuLoad = 0;
	/// Cube draw calls per frame; each draw is one cube. More than one spreads the cubes across the view frustum.
	uint32_t drawCalls = 1;
	/// Queue submissions per frame, one command buffer each. Never more than drawCalls.
	uint32_t submissions = 1;
};

/// Full PresentBench2 run configuration produced by CLI parsing.
struct BenchConfig
{
	/// Resolved WSI (Auto is resolved before window create).
	WsiBackend wsi = WsiBackend::Auto;
	/// Zero-based Vulkan physical-device index; nullopt picks first discrete/non-CPU presentable.
	std::optional<uint32_t> deviceIndex;
	/// Enable VK_LAYER_KHRONOS_validation.
	bool enableValidationLayer = false;
	/// Target frame interval in milliseconds; 0 = uncapped.
	uint32_t frameSleepMs = 10;
	/// When true, IntervalWaiter uses coarse sleep instead of abs nanosleep + spin.
	bool coarseFrameWait = false;
	/// Spike schedule period in milliseconds; 0 disables spikes (must be set together with spikeFrameMs).
	uint32_t spikePeriodMs = 0;
	/// Frame interval of each spike frame in milliseconds; 0 disables spikes. Must exceed frameSleepMs.
	uint32_t spikeFrameMs = 0;
	/// Exit after N app frames; nullopt = unlimited (until duration/quit/close).
	std::optional<uint32_t> frameCount;
	/// Wall-clock run limit in seconds; nullopt = no duration limit.
	std::optional<double> durationSeconds;
	/// GPU frames in flight (1 = serialized low-latency).
	uint32_t framesInFlight = 2;
	/// Optional log file path (empty = stderr only via default logger).
	std::string logPath;
	/// Swapchain parameters.
	SwapChainConfig swap;
	/// Workload parameters.
	WorkloadConfig workload;
	/// Print capabilities JSON and exit.
	bool describeCapabilities = false;
	/// Enable %command / %%{payload}%% stdio control protocol.
	bool enableStdioControl = false;
	/// Optional path for machine-readable result JSON.
	std::string resultJsonPath;
};
} // namespace pmon::lin::pb2
