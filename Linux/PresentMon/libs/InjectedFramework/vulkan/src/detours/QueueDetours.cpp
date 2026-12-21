// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "../CoreState.h"

#include <InjectedFramework/Log.h>

#include <CommonUtilities/log/LogLevel.h>

#include <vulkan/vulkan_core.h>

namespace pmon::lin::vlay {
using namespace util;

namespace {
/// Records `queue` (retrieved from `familyIndex`) so present interception can resolve its device and family
/// capabilities, and registers it with the loader so layered dispatch applies to it.
void RecordQueue_(const DeviceContext& device, const VkQueue queue, const uint32_t familyIndex, const char* caller)
{
	if (device.setDeviceLoaderData == nullptr) {
		ifr::Log(log::Level::Warn, "{}: SetDeviceLoaderData is missing", caller);
	} else if (const VkResult result = device.setDeviceLoaderData(device.device, queue); result != VK_SUCCESS) {
		ifr::Log(log::Level::Warn, "{}: SetDeviceLoaderData returned {}", caller, (int)result);
	}
	const VkQueueFlags flags =
		familyIndex < device.queueFamilies.size() ? device.queueFamilies[familyIndex].queueFlags : 0;
	CoreState::Get().AddQueue(QueueContext{
		.queue = queue,
		.device = device.device,
		.familyIndex = familyIndex,
		.familyFlags = flags,
	});
	ifr::Log(log::Level::Debug, "VkQueue {} registered (device {}, family {}, flags=0x{:x}, {})",
			 static_cast<void*>(queue), static_cast<void*>(device.device), familyIndex, flags, caller);
}
} // namespace

/// Forwards vkGetDeviceQueue and records the queue for present interception.
VKAPI_ATTR void VKAPI_CALL DetourGetDeviceQueue(VkDevice device, uint32_t queueFamilyIndex, uint32_t queueIndex,
												VkQueue* pQueue)
{
	const auto context = CoreState::Get().FindDevice(device);
	if (!context || context->dispatch.GetDeviceQueue == nullptr) {
		ifr::Log(log::Level::Warn, "vkGetDeviceQueue: missing downstream dispatch for device {}",
				 static_cast<void*>(device));
		// A void command cannot fail; hand back a null queue rather than leave the caller's handle unset.
		if (pQueue != nullptr) {
			*pQueue = VK_NULL_HANDLE;
		}
		return;
	}
	context->dispatch.GetDeviceQueue(device, queueFamilyIndex, queueIndex, pQueue);
	if (pQueue != nullptr && *pQueue != VK_NULL_HANDLE) {
		RecordQueue_(*context, *pQueue, queueFamilyIndex, "vkGetDeviceQueue");
	}
}

/// Same as DetourGetDeviceQueue for the VkDeviceQueueInfo2 entry point.
VKAPI_ATTR void VKAPI_CALL DetourGetDeviceQueue2(VkDevice device, const VkDeviceQueueInfo2* pQueueInfo, VkQueue* pQueue)
{
	const auto context = CoreState::Get().FindDevice(device);
	if (!context || context->dispatch.GetDeviceQueue2 == nullptr) {
		ifr::Log(log::Level::Warn, "vkGetDeviceQueue2: missing downstream dispatch for device {}",
				 static_cast<void*>(device));
		if (pQueue != nullptr) {
			*pQueue = VK_NULL_HANDLE;
		}
		return;
	}
	context->dispatch.GetDeviceQueue2(device, pQueueInfo, pQueue);
	if (pQueue != nullptr && *pQueue != VK_NULL_HANDLE) {
		RecordQueue_(*context, *pQueue, pQueueInfo != nullptr ? pQueueInfo->queueFamilyIndex : 0, "vkGetDeviceQueue2");
	}
}
} // namespace pmon::lin::vlay
