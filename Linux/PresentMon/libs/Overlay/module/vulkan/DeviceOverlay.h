// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include "VulkanHelpers.h"

#include <Ui/backend/ImGuiBackend.h>

#include <VulkanLayerCore/LayerContexts.h>

#include <vulkan/vulkan_core.h>

namespace pmon::lin::ovl::vk {
/** Overlay resources shared by every swapchain of one VkDevice: downstream dispatch, the font atlas GPU image (R8,
 * uploaded once through a recorder staging buffer), the font sampler and descriptor set, the pipeline layout, and the
 * two shader modules. Construction throws on any Vulkan failure (nothing leaks). Not thread-safe; the overlay
 * adapter serializes access. */
class DeviceOverlay
{
public:
	/// Creates all device-level overlay resources for `device`, uploading `fonts` (copied; need not outlive this).
	DeviceOverlay(const vlay::DeviceContext& device, const ui::FontAtlas& fonts);
	/// Destroys every resource; the caller guarantees no overlay GPU work is still pending.
	~DeviceOverlay();
	DeviceOverlay(const DeviceOverlay&) = delete;
	DeviceOverlay& operator=(const DeviceOverlay&) = delete;

	/// Downstream dispatch for this device.
	[[nodiscard]] const DeviceDispatch& GetDispatch() const { return dispatch_; }
	/// Pipeline layout: font descriptor set 0; push constants vertex [0,16) and fragment [16,20).
	[[nodiscard]] VkPipelineLayout GetPipelineLayout() const { return pipelineLayout_; }
	/// Descriptor set binding the font image + sampler at binding 0.
	[[nodiscard]] VkDescriptorSet GetFontDescriptorSet() const { return fontDescriptorSet_; }
	/// Vertex shader module.
	[[nodiscard]] VkShaderModule GetVertexShader() const { return vertexShader_; }
	/// Fragment shader module.
	[[nodiscard]] VkShaderModule GetFragmentShader() const { return fragmentShader_; }
	/// True until a command buffer carrying the font upload was submitted successfully.
	[[nodiscard]] bool NeedsFontUpload() const { return !fontUploadSubmitted_; }
	/// Records the staging-buffer to font-image copy and its layout transitions into `commandBuffer`.
	void RecordFontUpload(VkCommandBuffer commandBuffer) const;
	/// Marks the upload as submitted (later frames sample the image in SHADER_READ_ONLY_OPTIMAL).
	void MarkFontUploadSubmitted() { fontUploadSubmitted_ = true; }
private:
	/// Creates the GPU-side objects and stages `texels`; called from the constructor inside a cleanup guard.
	void CreateResources_(std::span<const uint8_t> texels);
	/// Destroys whatever CreateResources_ created (null-safe).
	void DestroyResources_() noexcept;

	/// Downstream dispatch (resolved first; every other member depends on it).
	DeviceDispatch dispatch_;
	/// Font atlas width in texels.
	uint32_t fontWidth_;
	/// Font atlas height in texels.
	uint32_t fontHeight_;
	/// Font image (R8_UNORM, optimal tiling).
	VkImage fontImage_ = VK_NULL_HANDLE;
	/// Device-local memory backing `fontImage_`.
	VkDeviceMemory fontMemory_ = VK_NULL_HANDLE;
	/// View of `fontImage_` (swizzled so .r carries coverage).
	VkImageView fontView_ = VK_NULL_HANDLE;
	/// Host-visible staging buffer holding the atlas texels until the device is destroyed.
	HostBuffer fontStaging_;
	/// Linear clamp sampler for the font atlas.
	VkSampler fontSampler_ = VK_NULL_HANDLE;
	/// Layout of the single combined-image-sampler set.
	VkDescriptorSetLayout descriptorSetLayout_ = VK_NULL_HANDLE;
	/// Pool owning `fontDescriptorSet_`.
	VkDescriptorPool descriptorPool_ = VK_NULL_HANDLE;
	/// Font descriptor set.
	VkDescriptorSet fontDescriptorSet_ = VK_NULL_HANDLE;
	/// Pipeline layout shared by every swapchain pipeline.
	VkPipelineLayout pipelineLayout_ = VK_NULL_HANDLE;
	/// Compiled overlay vertex shader.
	VkShaderModule vertexShader_ = VK_NULL_HANDLE;
	/// Compiled overlay fragment shader.
	VkShaderModule fragmentShader_ = VK_NULL_HANDLE;
	/// See NeedsFontUpload.
	bool fontUploadSubmitted_ = false;
};
} // namespace pmon::lin::ovl::vk
