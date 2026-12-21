// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

// Uploads the font atlas through a staging buffer and owns the descriptor set and pipeline layout that
// every swapchain's overlay pipeline shares.
#include "DeviceOverlay.h"

#include "OverlayShadersSpirv.h"

#include <array>

namespace pmon::lin::ovl::vk {
namespace {
/// Push-constant bytes read by the vertex shader (vec2 scale + vec2 translate).
constexpr uint32_t kVertexPushBytes = 4 * sizeof(float);
/// Push-constant bytes read by the fragment shader (uint linearizeColor at offset 16).
constexpr uint32_t kFragmentPushBytes = sizeof(uint32_t);

/// Creates a shader module from checked-in SPIR-V words; `operation` names the call in a VulkanError.
VkShaderModule CreateShaderModule_(const DeviceDispatch& dispatch, const uint32_t* words, const std::size_t count,
								   const char* operation)
{
	const VkShaderModuleCreateInfo info{
		.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
		.pNext = nullptr,
		.flags = 0,
		.codeSize = count * sizeof(uint32_t),
		.pCode = words,
	};
	VkShaderModule module = VK_NULL_HANDLE;
	CheckVk(dispatch.CreateShaderModule(dispatch.device, &info, nullptr, &module), operation);
	return module;
}
} // namespace

DeviceOverlay::DeviceOverlay(const vlay::DeviceContext& device, const ui::FontAtlas& fonts)
	: dispatch_(LoadOverlayDispatch(device))
	, fontWidth_(fonts.Width())
	, fontHeight_(fonts.Height())
{
	try {
		CreateResources_(fonts.AlphaPixels());
	} catch (...) {
		DestroyResources_();
		throw;
	}
}

DeviceOverlay::~DeviceOverlay() { DestroyResources_(); }

void DeviceOverlay::CreateResources_(const std::span<const uint8_t> texels)
{
	const DeviceDispatch& d = dispatch_;

	// Font image: R8 coverage, sampled by the fragment shader, filled by a buffer copy.
	const VkImageCreateInfo imageInfo{
		.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
		.pNext = nullptr,
		.flags = 0,
		.imageType = VK_IMAGE_TYPE_2D,
		.format = VK_FORMAT_R8_UNORM,
		.extent = {.width = fontWidth_, .height = fontHeight_, .depth = 1},
		.mipLevels = 1,
		.arrayLayers = 1,
		.samples = VK_SAMPLE_COUNT_1_BIT,
		.tiling = VK_IMAGE_TILING_OPTIMAL,
		.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
		.sharingMode = VK_SHARING_MODE_EXCLUSIVE,
		.queueFamilyIndexCount = 0,
		.pQueueFamilyIndices = nullptr,
		.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
	};
	CheckVk(d.CreateImage(d.device, &imageInfo, nullptr, &fontImage_), "vkCreateImage(font)");
	VkMemoryRequirements imageRequirements{};
	d.GetImageMemoryRequirements(d.device, fontImage_, &imageRequirements);
	const VkMemoryAllocateInfo imageAlloc{
		.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
		.pNext = nullptr,
		.allocationSize = imageRequirements.size,
		.memoryTypeIndex = FindMemoryType(d, imageRequirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT),
	};
	CheckVk(d.AllocateMemory(d.device, &imageAlloc, nullptr, &fontMemory_), "vkAllocateMemory(font)");
	CheckVk(d.BindImageMemory(d.device, fontImage_, fontMemory_, 0), "vkBindImageMemory(font)");

	// Swizzle the single channel so the shader reads coverage from .r regardless of driver defaults.
	const VkImageViewCreateInfo viewInfo{
		.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
		.pNext = nullptr,
		.flags = 0,
		.image = fontImage_,
		.viewType = VK_IMAGE_VIEW_TYPE_2D,
		.format = VK_FORMAT_R8_UNORM,
		.components = {.r = VK_COMPONENT_SWIZZLE_R,
					   .g = VK_COMPONENT_SWIZZLE_R,
					   .b = VK_COMPONENT_SWIZZLE_R,
					   .a = VK_COMPONENT_SWIZZLE_R},
		.subresourceRange = kColorRange,
	};
	CheckVk(d.CreateImageView(d.device, &viewInfo, nullptr, &fontView_), "vkCreateImageView(font)");

	// Staging buffer: filled now, copied by the first overlay command buffer (RecordFontUpload).
	EnsureHostBuffer(d, fontStaging_, texels.size_bytes(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
	WriteHostBuffer(d, fontStaging_, texels.data(), texels.size_bytes());

	const VkSamplerCreateInfo samplerInfo{
		.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
		.pNext = nullptr,
		.flags = 0,
		.magFilter = VK_FILTER_LINEAR,
		.minFilter = VK_FILTER_LINEAR,
		.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR,
		.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
		.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
		.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
		.mipLodBias = 0.0f,
		.anisotropyEnable = VK_FALSE,
		.maxAnisotropy = 1.0f,
		.compareEnable = VK_FALSE,
		.compareOp = VK_COMPARE_OP_ALWAYS,
		.minLod = 0.0f,
		.maxLod = 0.0f,
		.borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK,
		.unnormalizedCoordinates = VK_FALSE,
	};
	CheckVk(d.CreateSampler(d.device, &samplerInfo, nullptr, &fontSampler_), "vkCreateSampler");

	// Descriptor set 0 = font combined image sampler (immutable sampler).
	const VkDescriptorSetLayoutBinding binding{
		.binding = 0,
		.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
		.descriptorCount = 1,
		.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
		.pImmutableSamplers = &fontSampler_,
	};
	const VkDescriptorSetLayoutCreateInfo setLayoutInfo{
		.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
		.pNext = nullptr,
		.flags = 0,
		.bindingCount = 1,
		.pBindings = &binding,
	};
	CheckVk(d.CreateDescriptorSetLayout(d.device, &setLayoutInfo, nullptr, &descriptorSetLayout_),
			"vkCreateDescriptorSetLayout");
	const VkDescriptorPoolSize poolSize{
		.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
		.descriptorCount = 1,
	};
	const VkDescriptorPoolCreateInfo poolInfo{
		.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
		.pNext = nullptr,
		.flags = 0,
		.maxSets = 1,
		.poolSizeCount = 1,
		.pPoolSizes = &poolSize,
	};
	CheckVk(d.CreateDescriptorPool(d.device, &poolInfo, nullptr, &descriptorPool_), "vkCreateDescriptorPool");
	const VkDescriptorSetAllocateInfo setAlloc{
		.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
		.pNext = nullptr,
		.descriptorPool = descriptorPool_,
		.descriptorSetCount = 1,
		.pSetLayouts = &descriptorSetLayout_,
	};
	CheckVk(d.AllocateDescriptorSets(d.device, &setAlloc, &fontDescriptorSet_), "vkAllocateDescriptorSets");
	const VkDescriptorImageInfo imageDescriptor{
		.sampler = fontSampler_,
		.imageView = fontView_,
		.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
	};
	const VkWriteDescriptorSet write{
		.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
		.pNext = nullptr,
		.dstSet = fontDescriptorSet_,
		.dstBinding = 0,
		.dstArrayElement = 0,
		.descriptorCount = 1,
		.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
		.pImageInfo = &imageDescriptor,
		.pBufferInfo = nullptr,
		.pTexelBufferView = nullptr,
	};
	d.UpdateDescriptorSets(d.device, 1, &write, 0, nullptr);

	const std::array<VkPushConstantRange, 2> pushRanges{{
		{.stageFlags = VK_SHADER_STAGE_VERTEX_BIT, .offset = 0, .size = kVertexPushBytes},
		{.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT, .offset = kVertexPushBytes, .size = kFragmentPushBytes},
	}};
	const VkPipelineLayoutCreateInfo layoutInfo{
		.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
		.pNext = nullptr,
		.flags = 0,
		.setLayoutCount = 1,
		.pSetLayouts = &descriptorSetLayout_,
		.pushConstantRangeCount = (uint32_t)pushRanges.size(),
		.pPushConstantRanges = pushRanges.data(),
	};
	CheckVk(d.CreatePipelineLayout(d.device, &layoutInfo, nullptr, &pipelineLayout_), "vkCreatePipelineLayout");

	vertexShader_ =
		CreateShaderModule_(d, shaders::kSpirvVert, shaders::kSpirvVertCount, "vkCreateShaderModule(vertex)");
	fragmentShader_ =
		CreateShaderModule_(d, shaders::kSpirvFrag, shaders::kSpirvFragCount, "vkCreateShaderModule(fragment)");
}

void DeviceOverlay::DestroyResources_() noexcept
{
	const DeviceDispatch& d = dispatch_;
	if (fragmentShader_ != VK_NULL_HANDLE) {
		d.DestroyShaderModule(d.device, fragmentShader_, nullptr);
	}
	if (vertexShader_ != VK_NULL_HANDLE) {
		d.DestroyShaderModule(d.device, vertexShader_, nullptr);
	}
	if (pipelineLayout_ != VK_NULL_HANDLE) {
		d.DestroyPipelineLayout(d.device, pipelineLayout_, nullptr);
	}
	if (descriptorPool_ != VK_NULL_HANDLE) {
		d.DestroyDescriptorPool(d.device, descriptorPool_, nullptr);
	}
	if (descriptorSetLayout_ != VK_NULL_HANDLE) {
		d.DestroyDescriptorSetLayout(d.device, descriptorSetLayout_, nullptr);
	}
	if (fontSampler_ != VK_NULL_HANDLE) {
		d.DestroySampler(d.device, fontSampler_, nullptr);
	}
	DestroyHostBuffer(d, fontStaging_);
	if (fontView_ != VK_NULL_HANDLE) {
		d.DestroyImageView(d.device, fontView_, nullptr);
	}
	if (fontImage_ != VK_NULL_HANDLE) {
		d.DestroyImage(d.device, fontImage_, nullptr);
	}
	if (fontMemory_ != VK_NULL_HANDLE) {
		d.FreeMemory(d.device, fontMemory_, nullptr);
	}
}

void DeviceOverlay::RecordFontUpload(const VkCommandBuffer commandBuffer) const
{
	const DeviceDispatch& d = dispatch_;
	const VkImageMemoryBarrier toTransfer{
		.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
		.pNext = nullptr,
		.srcAccessMask = 0,
		.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
		.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
		.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
		.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
		.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
		.image = fontImage_,
		.subresourceRange = kColorRange,
	};
	d.CmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_HOST_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
						 nullptr, 1, &toTransfer);

	const VkBufferImageCopy region{
		.bufferOffset = 0,
		.bufferRowLength = 0,
		.bufferImageHeight = 0,
		.imageSubresource = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
							 .mipLevel = 0,
							 .baseArrayLayer = 0,
							 .layerCount = 1},
		.imageOffset = {.x = 0, .y = 0, .z = 0},
		.imageExtent = {.width = fontWidth_, .height = fontHeight_, .depth = 1},
	};
	d.CmdCopyBufferToImage(commandBuffer, fontStaging_.buffer, fontImage_, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
						   &region);

	const VkImageMemoryBarrier toShaderRead{
		.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
		.pNext = nullptr,
		.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
		.dstAccessMask = VK_ACCESS_SHADER_READ_BIT,
		.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
		.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
		.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
		.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
		.image = fontImage_,
		.subresourceRange = kColorRange,
	};
	d.CmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0,
						 nullptr, 0, nullptr, 1, &toShaderRead);
}
} // namespace pmon::lin::ovl::vk
