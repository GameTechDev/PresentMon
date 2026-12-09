// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <PresentBench2/Config.h>

#include <cstdint>
#include <string>
#include <vector>

namespace pmon::lin::pb2 {
/// One Vulkan physical device summary for capabilities JSON.
struct DeviceCapability
{
	/// Zero-based index in vkEnumeratePhysicalDevices order.
	uint32_t index = 0;
	/// VkPhysicalDeviceProperties::deviceName.
	std::string name;
	/// DRIVER_INFO string when VK_KHR_driver_properties is available.
	std::string driverInfo;
	/// True when deviceType is CPU (llvmpipe).
	bool isCpu = false;
	/// True when VK_EXT_present_timing is advertised.
	bool presentTimingExt = false;
	/// True when VK_KHR_present_id2 is advertised.
	bool presentId2 = false;
	/// True when VK_KHR_present_wait2 is advertised.
	bool presentWait2 = false;
};

/// WSI connectivity + present-mode probe for one backend.
struct WsiCapability
{
	/// WSI name (wayland/xcb).
	std::string name;
	/// True when the display connection succeeded.
	bool connectable = false;
	/// Failure reason when connectable is false.
	std::string reason;
	/// Supported present mode names when a surface could be created.
	std::vector<std::string> presentModes;
	/// Surface min/max image counts when available.
	uint32_t minImageCount = 0;
	uint32_t maxImageCount = 0;
};

/// Full capability report for --describe-capabilities.
struct CapabilityReport
{
	/// Wayland and XCB connectivity/present probes.
	std::vector<WsiCapability> wsi;
	/// Enumerated Vulkan devices.
	std::vector<DeviceCapability> devices;
};

/// Probes WSI and Vulkan capabilities without starting the frame loop.
[[nodiscard]] CapabilityReport ProbeCapabilities(const BenchConfig& config);
/// Serializes a capability report to JSON.
[[nodiscard]] std::string CapabilitiesToJson(const CapabilityReport& report);
} // namespace pmon::lin::pb2
