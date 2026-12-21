// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <VulkanLayerCore/AdapterRegistry.h>
#include <VulkanLayerCore/DeviceRouteTable.h>
#include <VulkanLayerCore/LayerContexts.h>
#include <VulkanLayerCore/PresentContext.h>

#include <limits> // IWYU pragma: keep (vk_small_containers.hpp uses std::numeric_limits without including it)
#include <vulkan/utility/vk_small_containers.hpp>
#include <vulkan/vk_layer.h>
#include <vulkan/vulkan_core.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

namespace pmon::lin::vlay {
/// Walks a Vulkan `pNext` chain for the first loader link of type `ChainLink` matching `sType` and `function`.
template <typename ChainLink>
[[nodiscard]] ChainLink* FindLoaderLink(const void* pNext, VkStructureType sType, VkLayerFunction function)
{
	for (const auto* pChain = static_cast<const ChainLink*>(pNext); pChain != nullptr;
		 pChain = static_cast<const ChainLink*>(pChain->pNext)) {
		if (pChain->sType == sType && pChain->function == function) {
			return const_cast<ChainLink*>(pChain);
		}
	}
	return nullptr;
}

/// Per-swapchain targets of one present batch (inline for typical batch sizes).
using PresentTargets = vku::small::vector<PresentTarget, 4>;

/// What the present detour needs about the presenting queue.
struct PresentRoute
{
	/// Presenting queue.
	QueueContext queue{};
	/// Owning device (its downstream vkQueuePresentKHR is non-null).
	std::shared_ptr<const DeviceContext> device{};
	/// Batch indices of swapchains the core had never seen (created through an unintercepted path); each was
	/// assigned its identity by this present.
	vku::small::vector<uint32_t, 4> untrackedIndices{};
};

/// Swapchain removed from the core's map at destruction (or with its device, when the application leaked it).
struct RetiredSwapchain
{
	/// Swapchain handle.
	VkSwapchainKHR swapchain = VK_NULL_HANDLE;
	/// Swapchain facts (null when the swapchain was first seen at present rather than at creation).
	std::shared_ptr<const SwapchainContext> context{};
	/// Identity it had.
	SurfaceId surfaceId = 0;
	/// Presents of this swapchain the core observed.
	uint64_t presents = 0;
};

/// Process-wide Vulkan core state: handle routing maps, the installed adapter registry, and identity allocation.
/// Locking: `mutex_` guards the maps and `registryMutex_` the registry. The two are never held together and
/// neither is held across downstream Vulkan calls, adapter hooks, or logging.
class CoreState
{
public:
	/// The single process-wide instance.
	[[nodiscard]] static CoreState& Get();

	/// Installed registry (null until composition: pure pass-through).
	[[nodiscard]] std::shared_ptr<const AdapterRegistry> Registry() const;
	/// Replaces the installed registry.
	void InstallRegistry(std::shared_ptr<const AdapterRegistry> registry);

	/// Allocates the next device identity (starts at 1).
	[[nodiscard]] ContextId AllocateContextId() { return identities_.NextContext(); }
	/// Allocates the next swapchain identity (starts at 1).
	[[nodiscard]] SurfaceId AllocateSurfaceId() { return identities_.NextSurface(); }

	/// Records a created instance.
	void AddInstance(std::shared_ptr<const InstanceContext> instance);
	/// Instance created through this layer, or null.
	[[nodiscard]] std::shared_ptr<const InstanceContext> FindInstance(VkInstance instance) const;
	/// Forgets an instance and its physical-device routing. `dispatchKey` is DispatchKey(instance), computed before the
	/// downstream destroy because the handle is not readable after it.
	void RemoveInstance(VkInstance instance, void* dispatchKey);
	/// Routes enumerated physical devices to their instance (for vkCreateDevice).
	void RoutePhysicalDevices(VkInstance instance, std::span<const VkPhysicalDevice> physicalDevices);
	/// Instance that enumerated `physicalDevice`, or null when unknown.
	[[nodiscard]] std::shared_ptr<const InstanceContext> FindInstanceForPhysicalDevice(
		VkPhysicalDevice physicalDevice) const;

	/// Records a created device.
	void AddDevice(std::shared_ptr<const DeviceContext> device);
	/// Device created through this layer, or null.
	[[nodiscard]] std::shared_ptr<const DeviceContext> FindDevice(VkDevice device) const;
	/// Device whose dispatch key is `dispatchKey`: lock-free through the route table, else under the lock. See
	/// FindDeviceContextByKey for the lifetime rules of the returned pointer and `keepAlive`.
	[[nodiscard]] const DeviceContext* FindDeviceByKey(void* dispatchKey,
													   std::shared_ptr<const DeviceContext>& keepAlive) const noexcept;
	/// Forgets a device and its queues; returns the queue count. Call RemoveDeviceSwapchains first. `dispatchKey` is
	/// DispatchKey(device), computed before the downstream destroy because the handle is not readable after it.
	std::size_t RemoveDevice(VkDevice device, void* dispatchKey);
	/// Removes the swapchains still tracked for `device` (the application leaked them past vkDestroyDevice).
	[[nodiscard]] std::vector<RetiredSwapchain> RemoveDeviceSwapchains(VkDevice device);
	/// Records a queue retrieved by the application.
	void AddQueue(const QueueContext& queue);
	/// Queue recorded by AddQueue, or nothing when the core never saw it retrieved.
	[[nodiscard]] std::optional<QueueContext> FindQueue(VkQueue queue) const;

	/// Records a created swapchain under its assigned identity.
	void AddSwapchain(std::shared_ptr<const SwapchainContext> swapchain);
	/// Removes a swapchain; empty when the core never saw it.
	std::optional<RetiredSwapchain> RemoveSwapchain(VkSwapchainKHR swapchain);
	/// Identity of a tracked swapchain; empty when the core does not track it (never seen, already removed, or null).
	[[nodiscard]] std::optional<SurfaceId> FindSurfaceId(VkSwapchainKHR swapchain) const;
	/// Resolves the presenting queue's device and assigns each swapchain in the batch its identity and next
	/// present serial (appended to `targets`). Empty, with nothing assigned, when the queue or device is unknown
	/// or the device has no downstream vkQueuePresentKHR.
	[[nodiscard]] std::optional<PresentRoute> RoutePresent(VkQueue queue, const VkPresentInfoKHR& presentInfo,
														   PresentTargets& targets);
private:
	/// One swapchain the core tracks.
	struct SwapchainRecord_
	{
		/// Facts from creation (null when first seen at present).
		std::shared_ptr<const SwapchainContext> context;
		/// Assigned identity.
		SurfaceId surfaceId = 0;
		/// Owning device.
		VkDevice device = VK_NULL_HANDLE;
		/// Presents observed so far (the last assigned serial).
		uint64_t presents = 0;
	};

	CoreState() = default;

	/// Guards every map below.
	mutable std::mutex mutex_;
	/// Instances keyed by dispatch slot.
	std::unordered_map<void*, std::shared_ptr<const InstanceContext>> instances_;
	/// Parent instance of each enumerated physical device, keyed by the physical device's dispatch slot.
	std::unordered_map<void*, VkInstance> physicalDevices_;
	/// Devices keyed by dispatch slot.
	std::unordered_map<void*, std::shared_ptr<const DeviceContext>> devices_;
	/// Lock-free route from dispatch slot to device for the hot-path lookup. Written only under `mutex_`, in step with
	/// `devices_`; the first device that did not fit is logged once (`routeOverflowLogged_`).
	DeviceRouteTable routes_;
	/// True once the route table overflow has been logged.
	bool routeOverflowLogged_ = false;
	/// Queues keyed by handle (queues of one device share a dispatch slot).
	std::unordered_map<VkQueue, QueueContext> queues_;
	/// Swapchains keyed by handle; erased at destruction so a reused handle gets a new identity.
	std::unordered_map<VkSwapchainKHR, SwapchainRecord_> swapchains_;
	/// Guards `registry_`.
	mutable std::mutex registryMutex_;
	/// Installed adapter set.
	std::shared_ptr<const AdapterRegistry> registry_;
	/// Context and surface identities.
	ifr::IdentityAllocator identities_;
};
} // namespace pmon::lin::vlay
