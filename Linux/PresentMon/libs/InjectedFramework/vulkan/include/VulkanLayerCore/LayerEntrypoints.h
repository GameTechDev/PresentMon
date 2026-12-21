// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <VulkanLayerCore/AdapterRegistry.h>

#include <vulkan/vk_layer.h>

#include <memory>

namespace pmon::lin::vlay {
/// Replaces the process-wide composition the dispatch core fans out to and logs `framework.describe`. Production
/// calls this once from the layer composition root before the loader issues any Vulkan call; tests may
/// reinstall between cases while no intercepted call is in flight. Adapter subscriptions decide which optional
/// intercepts the resolvers hand out; an empty composition makes the core a pure pass-through for them. Returns the
/// installed registry (tests use it to read exception counts and observe rows).
std::shared_ptr<const AdapterRegistry> InstallInjectedModuleComposition(InjectedModuleComposition composition);
/// Vulkan loader negotiation entry for libpmon_vulkan_layer.
VKAPI_ATTR VkResult VKAPI_CALL NegotiateLoaderLayerInterfaceVersion(VkNegotiateLayerInterface* versionStruct);
/// Layer instance proc addr resolver (returns core intercepts, forwards otherwise).
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL GetInstanceProcAddr(VkInstance instance, const char* name);
/// Layer device proc addr resolver (returns core intercepts, forwards otherwise).
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL GetDeviceProcAddr(VkDevice device, const char* name);
/// Intercepts instance creation and caches the downstream instance dispatch.
VKAPI_ATTR VkResult VKAPI_CALL CreateInstance(const VkInstanceCreateInfo* createInfo,
											  const VkAllocationCallbacks* allocator, VkInstance* instance);
/// Intercepts device creation, caches downstream device dispatch, and notifies adapters.
VKAPI_ATTR VkResult VKAPI_CALL CreateDevice(VkPhysicalDevice physicalDevice, const VkDeviceCreateInfo* createInfo,
											const VkAllocationCallbacks* allocator, VkDevice* device);
} // namespace pmon::lin::vlay
