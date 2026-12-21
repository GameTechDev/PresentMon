// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "../CoreState.h"

#include <VulkanLayerCore/LayerLookup.h>

#include <InjectedFramework/Log.h>

#include <CommonUtilities/log/LogLevel.h>

#include <vulkan/utility/vk_dispatch_table.h>
#include <vulkan/vk_layer.h>
#include <vulkan/vulkan_core.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>

namespace pmon::lin::vlay {
using namespace util;

namespace {
/// Returns a short label for VkPhysicalDeviceType in enumeration logs.
const char* PhysicalDeviceTypeName_(const VkPhysicalDeviceType type)
{
	switch (type) {
	case VK_PHYSICAL_DEVICE_TYPE_OTHER:
		return "other";
	case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU:
		return "integrated_gpu";
	case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:
		return "discrete_gpu";
	case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU:
		return "virtual_gpu";
	case VK_PHYSICAL_DEVICE_TYPE_CPU:
		return "cpu";
	default:
		return "unknown";
	}
}

/// Forwards one of the device-group enumeration commands (core 1.1 or VK_KHR_device_group_creation) and routes
/// every member physical device to `instance`: apps that enumerate only by group still reach vkCreateDevice with
/// a known parent instance.
VkResult EnumerateGroupsAndRoute_(const PFN_vkEnumeratePhysicalDeviceGroups downstream, const VkInstance instance,
								  uint32_t* pGroupCount, VkPhysicalDeviceGroupProperties* pGroups, const char* caller)
{
	if (downstream == nullptr) {
		ifr::Log(log::Level::Error, "{}: missing downstream dispatch for instance {}", caller,
				 static_cast<void*>(instance));
		return VK_ERROR_INITIALIZATION_FAILED;
	}
	const VkResult result = downstream(instance, pGroupCount, pGroups);
	if ((result != VK_SUCCESS && result != VK_INCOMPLETE) || pGroupCount == nullptr || pGroups == nullptr) {
		return result;
	}

	CoreState& state = CoreState::Get();
	std::size_t routed = 0;
	for (const VkPhysicalDeviceGroupProperties& group : std::span(pGroups, *pGroupCount)) {
		const uint32_t members = std::min<uint32_t>(group.physicalDeviceCount, VK_MAX_DEVICE_GROUP_SIZE);
		state.RoutePhysicalDevices(instance, std::span(group.physicalDevices, members));
		routed += members;
	}
	ifr::Log(log::Level::Debug, "{} on instance {}: {} group(s), {} physical device(s) routed", caller,
			 static_cast<void*>(instance), *pGroupCount, routed);
	return result;
}
} // namespace

/// Intercepts vkCreateInstance: advances the loader chain, calls downstream, and builds the instance dispatch table.
VKAPI_ATTR VkResult VKAPI_CALL DetourCreateInstance(const VkInstanceCreateInfo* pCreateInfo,
													const VkAllocationCallbacks* pAllocator, VkInstance* pInstance)
{
	if (pCreateInfo == nullptr || pInstance == nullptr) {
		ifr::Log(log::Level::Error, "vkCreateInstance: pCreateInfo or pInstance is null");
		return VK_ERROR_INITIALIZATION_FAILED;
	}
	VkLayerInstanceCreateInfo* pLinkInfo = FindLoaderLink<VkLayerInstanceCreateInfo>(
		pCreateInfo->pNext, VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO, VK_LAYER_LINK_INFO);
	if (pLinkInfo == nullptr || pLinkInfo->u.pLayerInfo == nullptr) {
		ifr::Log(log::Level::Error, "vkCreateInstance: missing VK_LAYER_LINK_INFO in pNext chain");
		return VK_ERROR_INITIALIZATION_FAILED;
	}

	const auto nextGipa = pLinkInfo->u.pLayerInfo->pfnNextGetInstanceProcAddr;
	// Move to the next layer in the stack before calling downstream create.
	pLinkInfo->u.pLayerInfo = pLinkInfo->u.pLayerInfo->pNext;

	const auto pfnCreateInstance = reinterpret_cast<PFN_vkCreateInstance>(nextGipa(nullptr, "vkCreateInstance"));
	if (pfnCreateInstance == nullptr) {
		ifr::Log(log::Level::Error, "vkCreateInstance: downstream vkCreateInstance unavailable");
		return VK_ERROR_INITIALIZATION_FAILED;
	}
	const VkResult result = pfnCreateInstance(pCreateInfo, pAllocator, pInstance);
	if (result != VK_SUCCESS) {
		ifr::Log(log::Level::Debug, "vkCreateInstance: downstream returned {}", (int)result);
		return result;
	}

	auto context = std::make_shared<InstanceContext>();
	context->instance = *pInstance;
	context->getInstanceProcAddr = nextGipa;
	vkuInitInstanceDispatchTable(*pInstance, &context->dispatch, nextGipa);
	CoreState::Get().AddInstance(std::move(context));
	ifr::Log(log::Level::Debug, "VkInstance {} created; layer dispatch installed", static_cast<void*>(*pInstance));
	return result;
}

/// Forwards vkDestroyInstance and drops the instance and its physical-device routing.
VKAPI_ATTR void VKAPI_CALL DetourDestroyInstance(VkInstance instance, const VkAllocationCallbacks* pAllocator)
{
	if (instance == VK_NULL_HANDLE) {
		return;
	}
	CoreState& state = CoreState::Get();
	// The dispatch key lives in the handle, which the downstream destroy frees: read it first.
	void* const dispatchKey = DispatchKey(instance);
	if (const auto context = state.FindInstance(instance); context && context->dispatch.DestroyInstance != nullptr) {
		context->dispatch.DestroyInstance(instance, pAllocator);
	} else {
		ifr::Log(log::Level::Warn, "vkDestroyInstance: no downstream dispatch for instance {}",
				 static_cast<void*>(instance));
	}
	state.RemoveInstance(instance, dispatchKey);
	ifr::Log(log::Level::Debug, "VkInstance {} destroyed", static_cast<void*>(instance));
}

/// Forwards enumeration and routes each physical device to its instance for later vkCreateDevice calls.
VKAPI_ATTR VkResult VKAPI_CALL DetourEnumeratePhysicalDevices(VkInstance instance, uint32_t* pPhysicalDeviceCount,
															  VkPhysicalDevice* pPhysicalDevices)
{
	CoreState& state = CoreState::Get();
	const auto context = state.FindInstance(instance);
	if (!context || context->dispatch.EnumeratePhysicalDevices == nullptr) {
		ifr::Log(log::Level::Error, "vkEnumeratePhysicalDevices: missing downstream dispatch");
		return VK_ERROR_INITIALIZATION_FAILED;
	}

	const VkResult result =
		context->dispatch.EnumeratePhysicalDevices(instance, pPhysicalDeviceCount, pPhysicalDevices);
	if ((result != VK_SUCCESS && result != VK_INCOMPLETE) || pPhysicalDeviceCount == nullptr) {
		return result;
	}
	if (pPhysicalDevices == nullptr) {
		ifr::Log(log::Level::Debug, "vkEnumeratePhysicalDevices on instance {}: count={}", static_cast<void*>(instance),
				 *pPhysicalDeviceCount);
		return result;
	}

	// Log adapter identity once per enumeration (debug), then record routing for vkCreateDevice.
	const std::span<const VkPhysicalDevice> physicalDevices(pPhysicalDevices, *pPhysicalDeviceCount);
	if (ifr::LogEnabled(log::Level::Debug) && context->dispatch.GetPhysicalDeviceProperties != nullptr) {
		for (std::size_t i = 0; i < physicalDevices.size(); ++i) {
			VkPhysicalDeviceProperties properties{};
			context->dispatch.GetPhysicalDeviceProperties(physicalDevices[i], &properties);
			ifr::Log(log::Level::Debug,
					 "physical device [{}] \"{}\" type={} vendorId=0x{:04x} deviceId=0x{:04x} driverVersion=0x{:08x} "
					 "handle={}",
					 i, properties.deviceName, PhysicalDeviceTypeName_(properties.deviceType), properties.vendorID,
					 properties.deviceID, properties.driverVersion, static_cast<void*>(physicalDevices[i]));
		}
	}
	state.RoutePhysicalDevices(instance, physicalDevices);
	return result;
}

/// Forwards core vkEnumeratePhysicalDeviceGroups and routes each member physical device to its instance.
VKAPI_ATTR VkResult VKAPI_CALL DetourEnumeratePhysicalDeviceGroups(VkInstance instance, uint32_t* pGroupCount,
																   VkPhysicalDeviceGroupProperties* pGroups)
{
	const auto context = CoreState::Get().FindInstance(instance);
	return EnumerateGroupsAndRoute_(context ? context->dispatch.EnumeratePhysicalDeviceGroups : nullptr, instance,
									pGroupCount, pGroups, "vkEnumeratePhysicalDeviceGroups");
}

/// Same as DetourEnumeratePhysicalDeviceGroups for the VK_KHR_device_group_creation alias.
VKAPI_ATTR VkResult VKAPI_CALL DetourEnumeratePhysicalDeviceGroupsKHR(VkInstance instance, uint32_t* pGroupCount,
																	  VkPhysicalDeviceGroupProperties* pGroups)
{
	const auto context = CoreState::Get().FindInstance(instance);
	return EnumerateGroupsAndRoute_(context ? context->dispatch.EnumeratePhysicalDeviceGroupsKHR : nullptr, instance,
									pGroupCount, pGroups, "vkEnumeratePhysicalDeviceGroupsKHR");
}
} // namespace pmon::lin::vlay
