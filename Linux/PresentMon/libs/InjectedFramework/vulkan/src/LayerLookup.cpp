// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <VulkanLayerCore/LayerLookup.h>

#include "CoreState.h"

#include <optional>

namespace pmon::lin::vlay {
const DeviceContext* FindDeviceContextByKey(void* const dispatchKey,
											std::shared_ptr<const DeviceContext>& keepAlive) noexcept
{
	return CoreState::Get().FindDeviceByKey(dispatchKey, keepAlive);
}

std::shared_ptr<const DeviceContext> FindDeviceContext(const VkDevice device)
{
	// The dispatch-slot key dereferences the handle, so the null handle is answered here.
	if (device == VK_NULL_HANDLE) {
		return nullptr;
	}
	return CoreState::Get().FindDevice(device);
}

std::shared_ptr<const DeviceContext> FindQueueDeviceContext(const VkQueue queue)
{
	if (queue == VK_NULL_HANDLE) {
		return nullptr;
	}
	const std::optional<QueueContext> queueContext = CoreState::Get().FindQueue(queue);
	if (!queueContext) {
		return nullptr;
	}
	return FindDeviceContext(queueContext->device);
}

std::optional<SurfaceId> FindSurfaceId(const VkSwapchainKHR swapchain)
{
	if (swapchain == VK_NULL_HANDLE) {
		return std::nullopt;
	}
	return CoreState::Get().FindSurfaceId(swapchain);
}
} // namespace pmon::lin::vlay
