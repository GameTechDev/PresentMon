// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <vulkan/vk_layer.h>
#include <vulkan/vk_platform.h>
#include <vulkan/vulkan_core.h>
#if defined(_WIN32)
#define PMON_VK_LAYER_EXPORT __declspec(dllexport)
#else
#define PMON_VK_LAYER_EXPORT __attribute__((visibility("default")))
#endif

#include "InjectedModuleComposition.h"

#include <VulkanLayerCore/LayerEntrypoints.h>

extern "C" {

PMON_VK_LAYER_EXPORT VkResult VKAPI_CALL
vkNegotiateLoaderLayerInterfaceVersion(VkNegotiateLayerInterface* pVersionStruct)
{
	pmon::lin::vlay::EnsureInjectedModulesComposed();
	return pmon::lin::vlay::NegotiateLoaderLayerInterfaceVersion(pVersionStruct);
}

PMON_VK_LAYER_EXPORT PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance instance, const char* name)
{
	pmon::lin::vlay::EnsureInjectedModulesComposed();
	return pmon::lin::vlay::GetInstanceProcAddr(instance, name);
}

PMON_VK_LAYER_EXPORT PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice device, const char* name)
{
	pmon::lin::vlay::EnsureInjectedModulesComposed();
	return pmon::lin::vlay::GetDeviceProcAddr(device, name);
}

PMON_VK_LAYER_EXPORT VkResult VKAPI_CALL vkCreateInstance(const VkInstanceCreateInfo* pCreateInfo,
														  const VkAllocationCallbacks* pAllocator,
														  VkInstance* pInstance)
{
	pmon::lin::vlay::EnsureInjectedModulesComposed();
	return pmon::lin::vlay::CreateInstance(pCreateInfo, pAllocator, pInstance);
}

PMON_VK_LAYER_EXPORT VkResult VKAPI_CALL vkCreateDevice(VkPhysicalDevice physicalDevice,
														const VkDeviceCreateInfo* pCreateInfo,
														const VkAllocationCallbacks* pAllocator, VkDevice* pDevice)
{
	pmon::lin::vlay::EnsureInjectedModulesComposed();
	return pmon::lin::vlay::CreateDevice(physicalDevice, pCreateInfo, pAllocator, pDevice);
}

} // extern "C"
