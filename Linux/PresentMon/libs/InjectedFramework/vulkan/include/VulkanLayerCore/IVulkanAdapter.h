// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <VulkanLayerCore/EditBuilders.h>
#include <VulkanLayerCore/HookSet.h>
#include <VulkanLayerCore/LayerContexts.h>
#include <VulkanLayerCore/PresentContext.h>

#include <vulkan/vulkan_core.h>

#include <string>

namespace pmon::lin::vlay {
/// One independent concern hosted by the Vulkan core (e.g. present measurement, overlay rendering).
/// Adapters never see each other. A adapter declares the hooks it overrides in `Subscribe`; the core calls only
/// subscribed hooks and returns downstream function pointers for optional intercepts no adapter needs. Order:
/// creation, edit, and before hooks run in registration order; teardown and after hooks run in reverse.
/// Hooks may run concurrently from different application threads (presents on different queues); each adapter
/// owns its synchronization. Hooks should not throw (the core catches, logs, and moves on as a last resort).
class IVulkanAdapter
{
public:
	virtual ~IVulkanAdapter() = default;

	/// Short stable name for logs, describe output, and edit attribution.
	[[nodiscard]] virtual std::string Name() const = 0;
	/// Declares the hooks this adapter overrides. Called once at composition; subscriptions are immutable after
	/// that because applications cache the function pointers the core hands out. Observe handlers bound here may
	/// capture `this`: the registry retracts every published handler list before it destroys the adapters, so the
	/// adapter outlives its handlers. The method is non-const for that reason (handlers may mutate adapter state).
	virtual void Subscribe(HookSet& hooks) = 0;

	/// Mutate (bespoke b): may request device extensions before downstream vkCreateDevice. Default: no edit.
	virtual void MutateDeviceCreateInfo(const PhysicalDeviceContext&, DeviceCreateEdit&) {}
	/// Lifecycle (bespoke a): called after downstream vkCreateDevice succeeded. Default: nothing.
	virtual void LifecycleDeviceCreated(const DeviceContext&) {}
	/// Lifecycle (bespoke a): called before downstream vkDestroyDevice (all swapchains should already be destroyed by
	/// the app). Default: nothing.
	virtual void LifecycleDeviceDestroying(const DeviceContext&) {}
	/// Mutate (bespoke b): may add image usage before downstream vkCreateSwapchainKHR. Default: no edit.
	virtual void MutateSwapchainCreateInfo(const DeviceContext&, SwapchainCreateEdit&) {}
	/// Lifecycle (bespoke a): called before downstream vkDestroySwapchainKHR. Default: nothing.
	virtual void LifecycleSwapchainDestroying(const DeviceContext&, const SwapchainContext&) {}
	/// Mutate (bespoke b): present stage "target complete": the application's image is finished and no augmentation ran
	/// yet (capture of the application image). Runs before every MutatePresentAugment; may chain GPU work and request
	/// an augmentation target via `present`. Default: nothing.
	virtual void MutatePresentTargetComplete(PresentContext&) {}
	/// Mutate (bespoke b): augmentation stage, called before the downstream present; may chain GPU work and
	/// present-info structures via `present`. Default: nothing.
	virtual void MutatePresentAugment(PresentContext&) {}
	/// Mutate (bespoke b): draws only this adapter's augmentation of the batch's first swapchain into `target` (see
	/// AugmentationTarget for the contract); true when it submitted work. Runs after every MutatePresentAugment when a
	/// TargetComplete adapter requested a target. Default: no work (false).
	virtual bool MutatePresentRenderAugmentation(const PresentContext&, const AugmentationTarget&) { return false; }
	/// Mutate (bespoke b): present stage "composed": every augmentation was submitted and the wait set covers the final
	/// image (capture of what is presented). Runs after MutatePresentRenderAugmentation, before the downstream present.
	/// Default: nothing.
	virtual void MutatePresentComposed(PresentContext&) {}
};
} // namespace pmon::lin::vlay
