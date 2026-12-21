// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <VulkanLayerCore/LayerEntrypoints.h>

#include "CoreState.h"
#include <VulkanLayerCore/InterceptTable.h>
#include "LayerDescribeEmit.h"

#include <VulkanLayerCore/AdapterRegistry.h>
#include <InjectedFramework/Log.h>

#include <CommonUtilities/log/LogLevel.h>

#include <vulkan/vk_layer.h>
#include <vulkan/vulkan_core.h>

#include <unistd.h>

#include <algorithm>
#include <memory>
#include <type_traits>
#include <utility>

namespace pmon::lin::vlay {
using namespace util;

std::remove_pointer_t<PFN_vkCreateInstance> DetourCreateInstance;
std::remove_pointer_t<PFN_vkCreateDevice> DetourCreateDevice;

std::shared_ptr<const AdapterRegistry> InstallInjectedModuleComposition(InjectedModuleComposition composition)
{
	auto registry = std::make_shared<const AdapterRegistry>(std::move(composition));
	const AdapterRegistry* pRegistry = registry.get();
	CoreState::Get().InstallRegistry(registry);
	EmitLayerDescribe(pRegistry, nullptr, "composition");
	return registry;
}

VKAPI_ATTR VkResult VKAPI_CALL NegotiateLoaderLayerInterfaceVersion(VkNegotiateLayerInterface* pVersionStruct)
{
	if (pVersionStruct == nullptr) {
		ifr::Log(log::Level::Error, "vkNegotiateLoaderLayerInterfaceVersion: pVersionStruct is null");
		return VK_ERROR_INITIALIZATION_FAILED;
	}
	pVersionStruct->loaderLayerInterfaceVersion =
		std::min(pVersionStruct->loaderLayerInterfaceVersion, (uint32_t)CURRENT_LOADER_LAYER_INTERFACE_VERSION);
	pVersionStruct->pfnGetInstanceProcAddr = GetInstanceProcAddr;
	pVersionStruct->pfnGetDeviceProcAddr = GetDeviceProcAddr;
	pVersionStruct->pfnGetPhysicalDeviceProcAddr = nullptr;
	ifr::Log(log::Level::Info, "PresentMon Vulkan layer loaded (loader interface version {}, pid {})",
			 pVersionStruct->loaderLayerInterfaceVersion, (int)getpid());
	return VK_SUCCESS;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL GetInstanceProcAddr(VkInstance instance, const char* name)
{
	if (name == nullptr) {
		ifr::Log(log::Level::Warn, "vkGetInstanceProcAddr: name is null");
		return nullptr;
	}
	CoreState& state = CoreState::Get();
	const std::shared_ptr<const AdapterRegistry> registry = state.Registry();
	const InterceptRow* row = FindInterceptRow(name, registry.get());
	const bool enabled = row != nullptr && IsInterceptEnabled(*row, registry.get());
	if (enabled && row->scope == InterceptScope::Global) {
		return row->detour();
	}
	// Without a known instance there is no downstream to ask. The loader documents
	// GetInstanceProcAddr(NULL, "vkCreateDevice") for layers, so enabled core rows still resolve here. Observe rows
	// route by a device handle, so without a known instance they are not handed out.
	const auto context = instance != VK_NULL_HANDLE ? state.FindInstance(instance) : nullptr;
	if (!context || context->getInstanceProcAddr == nullptr) {
		return enabled && !row->observe ? row->detour() : nullptr;
	}
	// Same rule as vkGetDeviceProcAddr: a detour only where downstream exposes the command (instance API version,
	// enabled extensions), so a detour never stands in for a command the caller could not otherwise get.
	const PFN_vkVoidFunction downstream = context->getInstanceProcAddr(instance, name);
	return enabled && downstream != nullptr ? row->detour() : downstream;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL GetDeviceProcAddr(VkDevice device, const char* name)
{
	if (name == nullptr) {
		ifr::Log(log::Level::Warn, "vkGetDeviceProcAddr: name is null");
		return nullptr;
	}
	// Invalid usage, but answer it safely: a detour handed out without any device has no context to run in.
	if (device == VK_NULL_HANDLE) {
		return nullptr;
	}
	CoreState& state = CoreState::Get();
	const std::shared_ptr<const AdapterRegistry> registry = state.Registry();
	const InterceptRow* row = FindInterceptRow(name, registry.get());
	const bool enabled =
		row != nullptr && row->scope == InterceptScope::Device && IsInterceptEnabled(*row, registry.get());
	const auto context = state.FindDevice(device);
	if (!context || context->getDeviceProcAddr == nullptr) {
		// An observe detour routes by the device it is handed, which must be one this layer created.
		return enabled && !row->observe ? row->detour() : nullptr;
	}
	// Only hand out an intercept when the downstream device exposes the entry point (extension enabled).
	const PFN_vkVoidFunction downstream = context->getDeviceProcAddr(device, name);
	return enabled && downstream != nullptr ? row->detour() : downstream;
}

VKAPI_ATTR VkResult VKAPI_CALL CreateInstance(const VkInstanceCreateInfo* pCreateInfo,
											  const VkAllocationCallbacks* pAllocator, VkInstance* pInstance)
{
	return DetourCreateInstance(pCreateInfo, pAllocator, pInstance);
}

VKAPI_ATTR VkResult VKAPI_CALL CreateDevice(VkPhysicalDevice physicalDevice, const VkDeviceCreateInfo* pCreateInfo,
											const VkAllocationCallbacks* pAllocator, VkDevice* pDevice)
{
	return DetourCreateDevice(physicalDevice, pCreateInfo, pAllocator, pDevice);
}
} // namespace pmon::lin::vlay
