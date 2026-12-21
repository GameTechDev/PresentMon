// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <PresentBench2/Config.h>

#include <CommonUtilities/cli/CliFramework.h>

#include <cstdint>
#include <string>

namespace pmon::lin::pb2::cli {
using util::cli::Flag;
using util::cli::Group;
using util::cli::Option;

/// presentbench2 command-line options.
struct Options : public util::cli::OptionsBase<Options>
{
private:
	Group gCore_{this, "Core", "PresentBench2 core options"};
public:
	Option<std::string> wsi{this, "--wsi", "auto",
							"Window system: auto (xcb when DISPLAY is set, else wayland when WAYLAND_DISPLAY is set), "
							"wayland, or xcb"};
	Option<uint32_t> device{this, "--device", 0u, "Zero-based Vulkan physical device index", CLI::Range(0u, 64u)};
	Flag enableValidationLayer{this, "--enable-validation-layer", "Enable VK_LAYER_KHRONOS_validation"};
	Option<std::string> log{this, "--log", "", "Optional log file path"};
	Option<uint32_t> frameSleep{this, "--frame-sleep", 10u, "Target frame interval in milliseconds (0 = uncapped)",
								CLI::Range(0u, 60000u)};
	Flag coarseFrameWait{this, "--coarse-frame-wait",
						 "Use sleep-based frame pacing instead of absolute nanosleep + spin"};
	Option<uint32_t> frameCount{this, "--frame-count", 0u, "Exit after N frames (0 = unlimited)",
								CLI::Range(0u, 100000000u)};
	Option<double> durationS{this, "--duration-s", 0.0, "Exit after N seconds (0 = unlimited)",
							 CLI::Range(0.0, 86400.0)};
	Option<uint32_t> framesInFlight{this, "--frames-in-flight", 2u, "GPU frames in flight (1 = serialized)",
									CLI::Range(1u, 4u)};
	Option<uint32_t> spikePeriodMs{this, "--spike-period-ms", 0u,
								   "Insert one spike frame every N ms (0 = off; needs --spike-ms)",
								   CLI::Range(0u, 60000u)};
	Option<uint32_t> spikeFrameMs{this, "--spike-ms", 0u,
								  "Frame interval of each spike frame in ms (0 = off; needs --spike-period-ms)",
								  CLI::Range(0u, 60000u)};
private:
	Group gSwap_{this, "Swapchain", "Swapchain options"};
public:
	Option<uint32_t> width{this, "--width", 1280u, "Window width", CLI::Range(1u, 16384u)};
	Option<uint32_t> height{this, "--height", 720u, "Window height", CLI::Range(1u, 16384u)};
	Option<uint32_t> bufferCount{this, "--buffer-count", 3u, "Requested swapchain minImageCount", CLI::Range(2u, 8u)};
	Option<std::string> vkMode{this, "--vk-mode", "immediate",
							   "Vulkan present mode: immediate, mailbox, fifo, fifo-relaxed"};
private:
	Group gWork_{this, "Workload", "Workload options"};
public:
	Option<uint32_t> clearsPerFrame{this, "--clears-per-frame", 1u, "Clears submitted per frame", CLI::Range(1u, 64u)};
	Option<uint32_t> cpuBusyMs{this, "--cpu-busy-ms", 0u, "CPU busy spin per frame in milliseconds",
							   CLI::Range(0u, 1000u)};
	Option<uint32_t> gpuLoad{this, "--gpu-load", 0u, "Fragment shader busy-loop iterations",
							 CLI::Range(0u, 100000000u)};
	Option<uint32_t> drawCalls{this, "--draw-calls", 1u,
							   "Cube draw calls per frame (more than 1 spreads the cubes across the view frustum)",
							   CLI::Range(1u, 4096u)};
	Option<uint32_t> submissions{this, "--submissions", 1u,
								 "Queue submissions per frame, one command buffer each (must not exceed --draw-calls)",
								 CLI::Range(1u, 256u)};
private:
	Group gControl_{this, "Control", "Control and output options"};
public:
	Flag describeCapabilities{this, "--describe-capabilities", "Print capabilities JSON and exit"};
	Flag enableStdioControl{this, "--enable-stdio-control", "Enable %command / %%{payload}%% stdio control protocol"};
	Option<std::string> resultJson{this, "--result-json", "", "Write machine-readable result JSON to this path"};

	static constexpr const char* description =
		"PresentBench2 - in-tree Vulkan presenting workload for PresentMon-Linux validation";
	static constexpr const char* name = "presentbench2";

	/// Converts parsed CLI options into a BenchConfig (throws on invalid combinations).
	[[nodiscard]] BenchConfig ToConfig() const;
};

/// Parses --wsi token (throws on invalid values).
[[nodiscard]] WsiBackend ParseWsiToken(const std::string& token);
/// Parses --vk-mode token (throws on invalid values).
[[nodiscard]] VkPresentMode ParsePresentModeToken(const std::string& token);
} // namespace pmon::lin::pb2::cli
