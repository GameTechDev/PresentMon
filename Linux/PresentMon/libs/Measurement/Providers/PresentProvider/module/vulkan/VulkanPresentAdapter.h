// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <VulkanLayerCore/IVulkanAdapter.h>

#include <atomic>
#include <string>

namespace pmon::lin::ifr {
class ModuleServices;
}

namespace pmon::lin::msr::present::vk {
/** Vulkan adapter of the present measurement module: translates device, swapchain, and present hooks into the Frame
 * channel payloads of PresentProto.h. It owns the Vulkan-specific mapping: native handles become opaque 64-bit values
 * and a present's VkResult is classified (VK_SUBOPTIMAL_KHR is a present, other errors are not). It also owns
 * Frame-channel emission: nothing is published once the runtime quiesced for process exit.
 *
 * Only device creation is a bespoke hook. Swapchain creation and destruction and presents are generic observers
 * (After vkCreateSwapchainKHR, Before vkDestroySwapchainKHR, After vkQueuePresentKHR) that read the core's facts from
 * the observe facets, so this module needs no core-specific hook to see them. */
class VulkanPresentAdapter final : public vlay::IVulkanAdapter
{
public:
	/// Adapter publishing Frame-channel records through `services` (which outlives it).
	explicit VulkanPresentAdapter(ifr::ModuleServices& services);

	[[nodiscard]] std::string Name() const override;
	/// Subscribes device creation (bespoke) and the generic observers of swapchain create and destroy and of present.
	void Subscribe(vlay::HookSet& hooks) override;
	/// Publishes the created device as a context.
	void LifecycleDeviceCreated(const vlay::DeviceContext& device) override;
private:
	/// After vkCreateSwapchainKHR: publishes the created swapchain (the facet) as a surface, on success only.
	void SurfaceObserved_(const vlay::ObserveContext& ctx, VkResult result);
	/// Before vkDestroySwapchainKHR: publishes the surface teardown (the facet names the retired swapchain).
	void SurfaceDestroyed_(const vlay::ObserveContext& ctx);
	/// After vkQueuePresentKHR: publishes one present per swapchain of the batch (the present facet).
	void Presented_(const vlay::ObserveContext& ctx, VkResult result);

	/// Process services: the Frame channel (RawEvents) and the quiescing flag.
	ifr::ModuleServices& services_;
	/// Set after the first present is logged.
	std::atomic<bool> loggedFirstPresent_{false};
};
} // namespace pmon::lin::msr::present::vk
