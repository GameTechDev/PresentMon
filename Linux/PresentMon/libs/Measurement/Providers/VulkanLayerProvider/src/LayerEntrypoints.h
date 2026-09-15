// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <vulkan/vk_layer.h>

namespace pmon::lin::vkp {
/// Vulkan loader negotiation entry for libpmon_vulkan_layer.
VkResult NegotiateLoaderLayerInterfaceVersion(VkNegotiateLayerInterface* versionStruct);
/// Layer instance proc addr resolver (forwards to PresentLayer dispatch).
PFN_vkVoidFunction GetInstanceProcAddr(VkInstance instance, const char* name);
/// Layer device proc addr resolver (forwards to PresentLayer dispatch).
PFN_vkVoidFunction GetDeviceProcAddr(VkDevice device, const char* name);
/// Intercepts instance creation and installs present instrumentation.
VkResult CreateInstance(const VkInstanceCreateInfo* createInfo, const VkAllocationCallbacks* allocator,
						VkInstance* instance);
/// Intercepts device creation and hooks queue present on the new device.
VkResult CreateDevice(VkPhysicalDevice physicalDevice, const VkDeviceCreateInfo* createInfo,
					  const VkAllocationCallbacks* allocator, VkDevice* device);
} // namespace pmon::lin::vkp
