// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <InjectedFramework/Identity.h>

#include <vulkan/utility/vk_dispatch_table.h>
#include <vulkan/vk_layer.h>
#include <vulkan/vulkan_core.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace pmon::lin::vlay {
/// Core-assigned identity of one VkDevice (the injected framework context identity); the handle is diagnostic only.
using ifr::ContextId;
/// Core-assigned identity of one VkSwapchainKHR (the injected framework surface identity), never reused even when the
/// driver hands out the same handle value again after destruction.
using ifr::SurfaceId;

/// Immutable snapshot of one VkInstance: the next element of the loader chain and its full dispatch table.
/// Every pointer in `dispatch` bypasses this layer (next layer or driver).
struct InstanceContext
{
	/// Instance handle returned to the application.
	VkInstance instance = VK_NULL_HANDLE;
	/// Next layer/driver vkGetInstanceProcAddr from the loader chain.
	PFN_vkGetInstanceProcAddr getInstanceProcAddr = nullptr;
	/// Downstream instance-level entry points (null where the instance does not expose one).
	VkuInstanceDispatchTable dispatch{};
};

/// Physical device a vkCreateDevice call targets, as seen before the device exists (device-create edits).
struct PhysicalDeviceContext
{
	/// Physical device handle passed by the application.
	VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
	/// Parent instance (from enumeration routing); null when the routing is unknown.
	std::shared_ptr<const InstanceContext> instance;
};

/// Immutable snapshot of one VkDevice as seen by the layer core, shared with adapters.
/// `dispatch` holds every downstream device entry point, resolved once at creation; calls through it bypass
/// this layer and can never re-enter the core.
struct DeviceContext
{
	/// Core-assigned device identity (see ContextId).
	ContextId id = 0;
	/// Device handle returned to the application.
	VkDevice device = VK_NULL_HANDLE;
	/// Physical device the device was created on.
	VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
	/// Parent instance (from enumeration routing); null when the routing is unknown.
	std::shared_ptr<const InstanceContext> instance;
	/// Downstream device proc addr from the loader chain.
	PFN_vkGetDeviceProcAddr getDeviceProcAddr = nullptr;
	/// Loader callback that installs dispatch on layer-created dispatchable children (command buffers).
	PFN_vkSetDeviceLoaderData setDeviceLoaderData = nullptr;
	/// Downstream device-level entry points (null where the device does not expose one).
	VkuDeviceDispatchTable dispatch{};
	/// Device extensions enabled downstream: the application's list plus core edits, in that order.
	std::vector<std::string> enabledExtensions;
	/// Queue family properties of `physicalDevice`, indexed by family index.
	std::vector<VkQueueFamilyProperties> queueFamilies;
	/// Adapter display name from VkPhysicalDeviceProperties (empty when unavailable).
	std::string deviceName;
};

/// One queue handle retrieved by the application through vkGetDeviceQueue / vkGetDeviceQueue2.
struct QueueContext
{
	/// Queue handle as passed to vkQueuePresentKHR.
	VkQueue queue = VK_NULL_HANDLE;
	/// Owning device.
	VkDevice device = VK_NULL_HANDLE;
	/// Queue family index the queue was retrieved from.
	uint32_t familyIndex = 0;
	/// Capability flags of that family (0 when the family index is out of range).
	VkQueueFlags familyFlags = 0;
};

/// Swapchain facts captured after a successful downstream vkCreateSwapchainKHR.
struct SwapchainContext
{
	/// Core-assigned swapchain identity (see SurfaceId).
	SurfaceId surfaceId = 0;
	/// Identity of the owning device.
	ContextId contextId = 0;
	/// Swapchain handle returned to the application.
	VkSwapchainKHR swapchain = VK_NULL_HANDLE;
	/// Owning device.
	VkDevice device = VK_NULL_HANDLE;
	/// Image format the swapchain was created with.
	VkFormat format = VK_FORMAT_UNDEFINED;
	/// Color space the swapchain was created with.
	VkColorSpaceKHR colorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
	/// Image extent at creation time.
	VkExtent2D extent{};
	/// Effective image usage after adapter edits (`MutateSwapchainCreateInfo`).
	VkImageUsageFlags imageUsage = 0;
	/// Swapchain create flags (e.g. protected).
	VkSwapchainCreateFlagsKHR createFlags = 0;
	/// Presentable images in index order (from downstream vkGetSwapchainImagesKHR).
	std::vector<VkImage> images;
};
} // namespace pmon::lin::vlay
