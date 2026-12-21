// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <VulkanLayerCore/LayerContexts.h>

#include <vulkan/vulkan_core.h>

#include <memory>
#include <optional>

namespace pmon::lin::vlay {
/// Loader dispatch key of a dispatchable handle: its first pointer word. The loader installs that word on a handle and
/// on the handles its children are created with, so a child's key equals its parent's (queues and command buffers
/// key to their device). Dereferences `handle`; the caller rules out null.
template <typename T>
[[nodiscard]] void* DispatchKey(T handle)
{
	return *reinterpret_cast<void**>(handle);
}

/** Device context whose loader dispatch key is `dispatchKey` (see DispatchKey), or null. Lock-free for the devices in
 * the core's route table (up to 64 at once); other devices take the locked path. The returned pointer is valid until
 * the device is destroyed, because Vulkan forbids a call on a device or its child objects to overlap vkDestroyDevice.
 * `keepAlive` receives the owning snapshot on the locked path and must outlive every use of the pointer; it stays
 * empty on a route hit. */
[[nodiscard]] const DeviceContext* FindDeviceContextByKey(void* dispatchKey,
														  std::shared_ptr<const DeviceContext>& keepAlive) noexcept;

/** Device context of `device` when this layer created it, or null (unknown, or the null handle). Thread-safe. The
 * returned snapshot stays valid after the device is destroyed, because the caller holds it. */
[[nodiscard]] std::shared_ptr<const DeviceContext> FindDeviceContext(VkDevice device);

/** Device context of the device that owns `queue`, or null when the layer never saw the queue retrieved.
 * The queue lookup works only while queue tracking is active. The core records queues in vkGetDeviceQueue, which it
 * intercepts only while an adapter subscribes a present-stage hook or observes vkQueuePresentKHR (kPresentHooks in
 * src/InterceptTable.cpp). A module that routes by queue must therefore subscribe a present-stage hook or observe the
 * present. */
[[nodiscard]] std::shared_ptr<const DeviceContext> FindQueueDeviceContext(VkQueue queue);

/** Core identity of `swapchain` (see SurfaceId), or nothing when the core does not track it: never seen, already
 * destroyed (the core removes it before the destroy handlers run), or the null handle. Covers swapchains the layer
 * created and swapchains first seen at present. Thread-safe. */
[[nodiscard]] std::optional<SurfaceId> FindSurfaceId(VkSwapchainKHR swapchain);
} // namespace pmon::lin::vlay
