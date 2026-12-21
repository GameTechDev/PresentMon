// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include "DeviceOverlay.h"
#include "VulkanHelpers.h"

#include <VulkanLayerCore/LayerContexts.h>
#include <VulkanLayerCore/PresentContext.h>

#include <vulkan/vulkan_core.h>

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace pmon::lin::ovl::vk {
/** Overlay rendering state for one swapchain: render pass (load, finish in PRESENT_SRC), pipeline, one image
 * view + framebuffer per swapchain image, and a per-image draw slot (command buffer, fence, semaphore, vertex and
 * index buffers). Construction throws on Vulkan failure (nothing leaks). Not thread-safe; the overlay adapter
 * serializes access. */
class SwapchainOverlay
{
public:
	/// Builds the pipeline and per-image targets for `swapchain` on `device` (which must outlive this object).
	SwapchainOverlay(DeviceOverlay& device, const vlay::SwapchainContext& swapchain);
	/// Waits (bounded) for in-flight overlay work, then destroys every resource.
	~SwapchainOverlay();
	SwapchainOverlay(const SwapchainOverlay&) = delete;
	SwapchainOverlay& operator=(const SwapchainOverlay&) = delete;

	/// Swapchain facts captured at creation.
	[[nodiscard]] const vlay::SwapchainContext& GetSwapchain() const { return swapchain_; }

	/** Records + submits `drawData` (one UI frame laid out for this swapchain's extent) onto swapchain image
	 * `imageIndex` on `queue` (family `queueFamily`, must support graphics). The submit waits on `waitSemaphores`
	 * (the application's render-complete semaphores) and signals the slot semaphore the present must wait on
	 * instead. `drawData` must hold vertices (the session returns no empty frames). Returns that semaphore, or
	 * empty when nothing was drawn (bad index, slot still busy).
	 * Throws VulkanError when recording or submission fails. */
	[[nodiscard]] std::optional<VkSemaphore> Draw(const struct ImDrawData& drawData, VkQueue queue,
												  uint32_t queueFamily, uint32_t imageIndex,
												  std::span<const VkSemaphore> waitSemaphores);
	/** Records + submits `drawData` into the offscreen augmentation `target` on `queue` with no semaphores (see
	 * vlay::AugmentationTarget). Never waits: returns false when the augmentation slot is still busy or the
	 * target does not match this swapchain's format and extent. Throws VulkanError. */
	bool DrawAugmentation(const struct ImDrawData& drawData, VkQueue queue, uint32_t queueFamily,
						  const vlay::AugmentationTarget& target);
private:
	/// Per-swapchain-image draw resources, reused when the same image index comes back.
	struct DrawSlot
	{
		/// Primary command buffer from `commandPool_` (loader dispatch installed).
		VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
		/// Signaled when the slot's last submission finished.
		VkFence fence = VK_NULL_HANDLE;
		/// Signaled by the overlay submit; the downstream present waits on it.
		VkSemaphore semaphore = VK_NULL_HANDLE;
		/// Vertex data for the slot's last frame.
		HostBuffer vertices;
		/// Index data for the slot's last frame.
		HostBuffer indices;
		/// True while a submission using this slot may still be executing.
		bool inFlight = false;
	};

	/// Creates render pass, pipeline, views, and framebuffers; called from the constructor inside a guard.
	void CreateResources_();
	/// Destroys everything CreateResources_ and Draw created (null-safe).
	void DestroyResources_() noexcept;
	/// Creates the command pool for `queueFamily` on first use; throws when later presents switch families.
	void EnsureCommandPool_(uint32_t queueFamily);
	/// Returns the idle slot for `imageIndex` (creating it on first use), or null when its fence timed out.
	DrawSlot* AcquireSlot_(uint32_t imageIndex);
	/// Allocates the command buffer and fence of `slot` (and its semaphore when `withSemaphore`).
	void InitSlot_(DrawSlot& slot, bool withSemaphore);
	/// Creates a render pass over this swapchain's format: LOAD/STORE from COLOR_ATTACHMENT_OPTIMAL to
	/// `finalLayout` (pipeline-compatible with every other pass it creates).
	[[nodiscard]] VkRenderPass CreateRenderPass_(VkImageLayout finalLayout) const;
	/// Uploads the geometry of `drawData` into `slot` and records the ImGui draw commands into its command buffer
	/// inside `renderPass` on `framebuffer`. A non-null `presentImage` is first moved from PRESENT_SRC_KHR to color
	/// attachment layout.
	void RecordDraw_(DrawSlot& slot, VkRenderPass renderPass, VkFramebuffer framebuffer, VkImage presentImage,
					 const struct ImDrawData& drawData);

	/// Device-level resources (font, pipeline layout, shaders, dispatch).
	DeviceOverlay& device_;
	/// Swapchain facts (images, format, extent) captured at creation.
	vlay::SwapchainContext swapchain_;
	/// True when the swapchain format is *_SRGB (shader linearizes vertex colors).
	bool srgbTarget_ = false;
	/// Render pass: one color attachment, LOAD/STORE, COLOR_ATTACHMENT_OPTIMAL -> PRESENT_SRC_KHR.
	VkRenderPass renderPass_ = VK_NULL_HANDLE;
	/// ImDrawData pipeline (alpha blending, dynamic viewport/scissor).
	VkPipeline pipeline_ = VK_NULL_HANDLE;
	/// One view per swapchain image.
	std::vector<VkImageView> imageViews_;
	/// One framebuffer per swapchain image.
	std::vector<VkFramebuffer> framebuffers_;
	/// Command pool for the present queue family; created on first draw.
	VkCommandPool commandPool_ = VK_NULL_HANDLE;
	/// Queue family `commandPool_` was created for.
	uint32_t commandPoolFamily_ = 0;
	/// Draw slots indexed by swapchain image index (created lazily).
	std::vector<DrawSlot> slots_;
	/// Augmentation-only pass (COLOR_ATTACHMENT_OPTIMAL both ends); created on the first augmentation draw.
	VkRenderPass augmentPass_ = VK_NULL_HANDLE;
	/// Framebuffer over the current augmentation target's view.
	VkFramebuffer augmentFramebuffer_ = VK_NULL_HANDLE;
	/// Id of the augmentation target `augmentFramebuffer_` was built for.
	uint64_t augmentTargetId_ = 0;
	/// Draw slot of augmentation submissions (no semaphore).
	DrawSlot augmentSlot_;
};
} // namespace pmon::lin::ovl::vk
