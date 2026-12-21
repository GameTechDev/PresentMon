// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

// Draws ImGui geometry onto the presented image: a load/store render pass, one alpha-blended pipeline, and
// one fenced command buffer per swapchain image.
#include "SwapchainOverlay.h"

#include <InjectedFramework/Log.h>

#include <CommonUtilities/log/LogLevel.h>

#include <imgui.h>

#include <algorithm>
#include <array>
#include <format>
#include <utility>

namespace pmon::lin::ovl::vk {
using namespace util;

namespace {
/// Upper bound on waiting for a slot's previous overlay submission (ns); a hung GPU skips frames instead.
constexpr uint64_t kSlotFenceTimeoutNs = 1'000'000'000;

/// Vertex push constants (the overlay vertex shader's layout).
struct VertexPushConstants
{
	/// Pixel to NDC scale.
	std::array<float, 2> scale;
	/// Pixel to NDC translation.
	std::array<float, 2> translate;
};

/// True for swapchain formats whose writes are sRGB-encoded by the hardware.
bool IsSrgbFormat_(const VkFormat format)
{
	switch (format) {
	case VK_FORMAT_R8G8B8A8_SRGB:
	case VK_FORMAT_B8G8R8A8_SRGB:
	case VK_FORMAT_A8B8G8R8_SRGB_PACK32:
	case VK_FORMAT_R8G8B8_SRGB:
	case VK_FORMAT_B8G8R8_SRGB:
		return true;
	default:
		return false;
	}
}
} // namespace

SwapchainOverlay::SwapchainOverlay(DeviceOverlay& device, const vlay::SwapchainContext& swapchain)
	: device_(device)
	, swapchain_(swapchain)
	, srgbTarget_(IsSrgbFormat_(swapchain.format))
{
	try {
		CreateResources_();
	} catch (...) {
		DestroyResources_();
		throw;
	}
}

SwapchainOverlay::~SwapchainOverlay() { DestroyResources_(); }

VkRenderPass SwapchainOverlay::CreateRenderPass_(const VkImageLayout finalLayout) const
{
	const DeviceDispatch& d = device_.GetDispatch();
	const VkAttachmentDescription attachment{
		.flags = 0,
		.format = swapchain_.format,
		.samples = VK_SAMPLE_COUNT_1_BIT,
		.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD,
		.storeOp = VK_ATTACHMENT_STORE_OP_STORE,
		.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
		.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
		.initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
		.finalLayout = finalLayout,
	};
	const VkAttachmentReference colorRef{.attachment = 0, .layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
	const VkSubpassDescription subpass{
		.flags = 0,
		.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
		.inputAttachmentCount = 0,
		.pInputAttachments = nullptr,
		.colorAttachmentCount = 1,
		.pColorAttachments = &colorRef,
		.pResolveAttachments = nullptr,
		.pDepthStencilAttachment = nullptr,
		.preserveAttachmentCount = 0,
		.pPreserveAttachments = nullptr,
	};
	const VkSubpassDependency dependency{
		.srcSubpass = VK_SUBPASS_EXTERNAL,
		.dstSubpass = 0,
		.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
		.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
		.srcAccessMask = 0,
		.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
		.dependencyFlags = 0,
	};
	const VkRenderPassCreateInfo renderPassInfo{
		.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
		.pNext = nullptr,
		.flags = 0,
		.attachmentCount = 1,
		.pAttachments = &attachment,
		.subpassCount = 1,
		.pSubpasses = &subpass,
		.dependencyCount = 1,
		.pDependencies = &dependency,
	};
	VkRenderPass renderPass = VK_NULL_HANDLE;
	CheckVk(d.CreateRenderPass(d.device, &renderPassInfo, nullptr, &renderPass), "vkCreateRenderPass");
	return renderPass;
}

void SwapchainOverlay::CreateResources_()
{
	const DeviceDispatch& d = device_.GetDispatch();

	// Render pass: draw on top of the finished image (LOAD), hand it back in PRESENT_SRC_KHR.
	renderPass_ = CreateRenderPass_(VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
	// Pipeline: ImDrawVert input, alpha blending, no depth, dynamic viewport and scissor.
	const std::array<VkPipelineShaderStageCreateInfo, 2> stages{{
		{.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
		 .pNext = nullptr,
		 .flags = 0,
		 .stage = VK_SHADER_STAGE_VERTEX_BIT,
		 .module = device_.GetVertexShader(),
		 .pName = "main",
		 .pSpecializationInfo = nullptr},
		{.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
		 .pNext = nullptr,
		 .flags = 0,
		 .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
		 .module = device_.GetFragmentShader(),
		 .pName = "main",
		 .pSpecializationInfo = nullptr},
	}};
	const VkVertexInputBindingDescription vertexBinding{
		.binding = 0,
		.stride = sizeof(ImDrawVert),
		.inputRate = VK_VERTEX_INPUT_RATE_VERTEX,
	};
	const std::array<VkVertexInputAttributeDescription, 3> vertexAttributes{{
		{.location = 0, .binding = 0, .format = VK_FORMAT_R32G32_SFLOAT, .offset = offsetof(ImDrawVert, pos)},
		{.location = 1, .binding = 0, .format = VK_FORMAT_R32G32_SFLOAT, .offset = offsetof(ImDrawVert, uv)},
		{.location = 2, .binding = 0, .format = VK_FORMAT_R8G8B8A8_UNORM, .offset = offsetof(ImDrawVert, col)},
	}};
	const VkPipelineVertexInputStateCreateInfo vertexInput{
		.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
		.pNext = nullptr,
		.flags = 0,
		.vertexBindingDescriptionCount = 1,
		.pVertexBindingDescriptions = &vertexBinding,
		.vertexAttributeDescriptionCount = (uint32_t)vertexAttributes.size(),
		.pVertexAttributeDescriptions = vertexAttributes.data(),
	};
	const VkPipelineInputAssemblyStateCreateInfo inputAssembly{
		.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
		.pNext = nullptr,
		.flags = 0,
		.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
		.primitiveRestartEnable = VK_FALSE,
	};
	const VkPipelineViewportStateCreateInfo viewportState{
		.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
		.pNext = nullptr,
		.flags = 0,
		.viewportCount = 1,
		.pViewports = nullptr,
		.scissorCount = 1,
		.pScissors = nullptr,
	};
	const VkPipelineRasterizationStateCreateInfo rasterization{
		.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
		.pNext = nullptr,
		.flags = 0,
		.depthClampEnable = VK_FALSE,
		.rasterizerDiscardEnable = VK_FALSE,
		.polygonMode = VK_POLYGON_MODE_FILL,
		.cullMode = VK_CULL_MODE_NONE,
		.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE,
		.depthBiasEnable = VK_FALSE,
		.depthBiasConstantFactor = 0.0f,
		.depthBiasClamp = 0.0f,
		.depthBiasSlopeFactor = 0.0f,
		.lineWidth = 1.0f,
	};
	const VkPipelineMultisampleStateCreateInfo multisample{
		.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
		.pNext = nullptr,
		.flags = 0,
		.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
		.sampleShadingEnable = VK_FALSE,
		.minSampleShading = 0.0f,
		.pSampleMask = nullptr,
		.alphaToCoverageEnable = VK_FALSE,
		.alphaToOneEnable = VK_FALSE,
	};
	const VkPipelineColorBlendAttachmentState blendAttachment{
		.blendEnable = VK_TRUE,
		.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA,
		.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
		.colorBlendOp = VK_BLEND_OP_ADD,
		.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
		.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
		.alphaBlendOp = VK_BLEND_OP_ADD,
		.colorWriteMask =
			VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
	};
	const VkPipelineColorBlendStateCreateInfo colorBlend{
		.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
		.pNext = nullptr,
		.flags = 0,
		.logicOpEnable = VK_FALSE,
		.logicOp = VK_LOGIC_OP_COPY,
		.attachmentCount = 1,
		.pAttachments = &blendAttachment,
		.blendConstants = {0.0f, 0.0f, 0.0f, 0.0f},
	};
	const std::array<VkDynamicState, 2> dynamicStates{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
	const VkPipelineDynamicStateCreateInfo dynamicState{
		.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
		.pNext = nullptr,
		.flags = 0,
		.dynamicStateCount = (uint32_t)dynamicStates.size(),
		.pDynamicStates = dynamicStates.data(),
	};
	const VkGraphicsPipelineCreateInfo pipelineInfo{
		.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
		.pNext = nullptr,
		.flags = 0,
		.stageCount = (uint32_t)stages.size(),
		.pStages = stages.data(),
		.pVertexInputState = &vertexInput,
		.pInputAssemblyState = &inputAssembly,
		.pTessellationState = nullptr,
		.pViewportState = &viewportState,
		.pRasterizationState = &rasterization,
		.pMultisampleState = &multisample,
		.pDepthStencilState = nullptr,
		.pColorBlendState = &colorBlend,
		.pDynamicState = &dynamicState,
		.layout = device_.GetPipelineLayout(),
		.renderPass = renderPass_,
		.subpass = 0,
		.basePipelineHandle = VK_NULL_HANDLE,
		.basePipelineIndex = -1,
	};
	CheckVk(d.CreateGraphicsPipelines(d.device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &pipeline_),
			"vkCreateGraphicsPipelines");

	// One view + framebuffer per presentable image.
	imageViews_.reserve(swapchain_.images.size());
	framebuffers_.reserve(swapchain_.images.size());
	for (const VkImage image : swapchain_.images) {
		const VkImageViewCreateInfo viewInfo{
			.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
			.pNext = nullptr,
			.flags = 0,
			.image = image,
			.viewType = VK_IMAGE_VIEW_TYPE_2D,
			.format = swapchain_.format,
			.components = {.r = VK_COMPONENT_SWIZZLE_IDENTITY,
						   .g = VK_COMPONENT_SWIZZLE_IDENTITY,
						   .b = VK_COMPONENT_SWIZZLE_IDENTITY,
						   .a = VK_COMPONENT_SWIZZLE_IDENTITY},
			.subresourceRange = kColorRange,
		};
		VkImageView view = VK_NULL_HANDLE;
		CheckVk(d.CreateImageView(d.device, &viewInfo, nullptr, &view), "vkCreateImageView(swapchain)");
		imageViews_.push_back(view);

		const VkFramebufferCreateInfo framebufferInfo{
			.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
			.pNext = nullptr,
			.flags = 0,
			.renderPass = renderPass_,
			.attachmentCount = 1,
			.pAttachments = &view,
			.width = swapchain_.extent.width,
			.height = swapchain_.extent.height,
			.layers = 1,
		};
		VkFramebuffer framebuffer = VK_NULL_HANDLE;
		CheckVk(d.CreateFramebuffer(d.device, &framebufferInfo, nullptr, &framebuffer), "vkCreateFramebuffer");
		framebuffers_.push_back(framebuffer);
	}
	slots_.resize(swapchain_.images.size());
}

void SwapchainOverlay::DestroyResources_() noexcept
{
	const DeviceDispatch& d = device_.GetDispatch();

	// Wait for in-flight overlay submissions before destroying anything they reference.
	slots_.push_back(std::exchange(augmentSlot_, {}));
	std::vector<VkFence> pending;
	for (const DrawSlot& slot : slots_) {
		if (slot.inFlight) {
			pending.push_back(slot.fence);
		}
	}
	if (!pending.empty()) {
		if (const VkResult waitResult =
				d.WaitForFences(d.device, (uint32_t)pending.size(), pending.data(), VK_TRUE, kSlotFenceTimeoutNs);
			waitResult != VK_SUCCESS) {
			// The GPU may still execute those draws, and they reference the slots, the pool, the framebuffers,
			// views, pipeline, and render passes: destroying any of them could crash the driver, so all are leaked.
			ifr::Log(log::Level::Warn,
					 "overlay teardown: waiting for {} in-flight draw(s) returned {}; leaking the swapchain's overlay "
					 "resources",
					 pending.size(), (int)waitResult);
			slots_.clear();
			return;
		}
	}

	for (DrawSlot& slot : slots_) {
		DestroyHostBuffer(d, slot.vertices);
		DestroyHostBuffer(d, slot.indices);
		if (slot.semaphore != VK_NULL_HANDLE) {
			d.DestroySemaphore(d.device, slot.semaphore, nullptr);
		}
		if (slot.fence != VK_NULL_HANDLE) {
			d.DestroyFence(d.device, slot.fence, nullptr);
		}
		if (slot.commandBuffer != VK_NULL_HANDLE) {
			d.FreeCommandBuffers(d.device, commandPool_, 1, &slot.commandBuffer);
		}
	}
	slots_.clear();
	if (commandPool_ != VK_NULL_HANDLE) {
		d.DestroyCommandPool(d.device, commandPool_, nullptr);
	}
	if (augmentFramebuffer_ != VK_NULL_HANDLE) {
		d.DestroyFramebuffer(d.device, augmentFramebuffer_, nullptr);
	}
	for (const VkFramebuffer framebuffer : framebuffers_) {
		d.DestroyFramebuffer(d.device, framebuffer, nullptr);
	}
	for (const VkImageView view : imageViews_) {
		d.DestroyImageView(d.device, view, nullptr);
	}
	if (pipeline_ != VK_NULL_HANDLE) {
		d.DestroyPipeline(d.device, pipeline_, nullptr);
	}
	for (const VkRenderPass pass : {renderPass_, augmentPass_}) {
		if (pass != VK_NULL_HANDLE) {
			d.DestroyRenderPass(d.device, pass, nullptr);
		}
	}
}

void SwapchainOverlay::EnsureCommandPool_(const uint32_t queueFamily)
{
	if (commandPool_ != VK_NULL_HANDLE) {
		if (queueFamily != commandPoolFamily_) {
			throw std::runtime_error(
				std::format("present queue family changed {} -> {} (unsupported)", commandPoolFamily_, queueFamily));
		}
		return;
	}
	const DeviceDispatch& d = device_.GetDispatch();
	const VkCommandPoolCreateInfo poolInfo{
		.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
		.pNext = nullptr,
		.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
		.queueFamilyIndex = queueFamily,
	};
	CheckVk(d.CreateCommandPool(d.device, &poolInfo, nullptr, &commandPool_), "vkCreateCommandPool");
	commandPoolFamily_ = queueFamily;
}

void SwapchainOverlay::InitSlot_(DrawSlot& slot, const bool withSemaphore)
{
	const DeviceDispatch& d = device_.GetDispatch();
	try {
		const VkCommandBufferAllocateInfo allocInfo{
			.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
			.pNext = nullptr,
			.commandPool = commandPool_,
			.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
			.commandBufferCount = 1,
		};
		CheckVk(d.AllocateCommandBuffers(d.device, &allocInfo, &slot.commandBuffer), "vkAllocateCommandBuffers");
		CheckVk(d.setDeviceLoaderData(d.device, slot.commandBuffer), "SetDeviceLoaderData(command buffer)");
		const VkFenceCreateInfo fenceInfo{.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, .pNext = nullptr, .flags = 0};
		CheckVk(d.CreateFence(d.device, &fenceInfo, nullptr, &slot.fence), "vkCreateFence");
		if (withSemaphore) {
			const VkSemaphoreCreateInfo semaphoreInfo{
				.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
				.pNext = nullptr,
				.flags = 0,
			};
			CheckVk(d.CreateSemaphore(d.device, &semaphoreInfo, nullptr, &slot.semaphore), "vkCreateSemaphore");
		}
	} catch (...) {
		// Roll back the partial setup: a slot with a command buffer but no fence must never reach the fence calls.
		if (slot.semaphore != VK_NULL_HANDLE) {
			d.DestroySemaphore(d.device, slot.semaphore, nullptr);
		}
		if (slot.fence != VK_NULL_HANDLE) {
			d.DestroyFence(d.device, slot.fence, nullptr);
		}
		if (slot.commandBuffer != VK_NULL_HANDLE) {
			d.FreeCommandBuffers(d.device, commandPool_, 1, &slot.commandBuffer);
		}
		slot.semaphore = VK_NULL_HANDLE;
		slot.fence = VK_NULL_HANDLE;
		slot.commandBuffer = VK_NULL_HANDLE;
		throw;
	}
}

SwapchainOverlay::DrawSlot* SwapchainOverlay::AcquireSlot_(const uint32_t imageIndex)
{
	const DeviceDispatch& d = device_.GetDispatch();
	DrawSlot& slot = slots_[imageIndex];
	if (slot.commandBuffer == VK_NULL_HANDLE) {
		InitSlot_(slot, true);
		return &slot;
	}
	// Reuse: the previous submission for this image must have finished before re-recording.
	if (slot.inFlight) {
		const VkResult waitResult = d.WaitForFences(d.device, 1, &slot.fence, VK_TRUE, kSlotFenceTimeoutNs);
		if (waitResult == VK_TIMEOUT) {
			return nullptr;
		}
		CheckVk(waitResult, "vkWaitForFences(overlay slot)");
		slot.inFlight = false;
	}
	CheckVk(d.ResetFences(d.device, 1, &slot.fence), "vkResetFences(overlay slot)");
	return &slot;
}

void SwapchainOverlay::RecordDraw_(DrawSlot& slot, const VkRenderPass renderPass, const VkFramebuffer framebuffer,
								   const VkImage presentImage, const ImDrawData& drawData)
{
	const DeviceDispatch& d = device_.GetDispatch();
	const VkCommandBuffer cmd = slot.commandBuffer;

	// Upload this frame's geometry into the slot's host-visible buffers.
	const VkDeviceSize vertexBytes = (VkDeviceSize)drawData.TotalVtxCount * sizeof(ImDrawVert);
	const VkDeviceSize indexBytes = (VkDeviceSize)drawData.TotalIdxCount * sizeof(ImDrawIdx);
	EnsureHostBuffer(d, slot.vertices, vertexBytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
	EnsureHostBuffer(d, slot.indices, indexBytes, VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
	std::vector<ImDrawVert> vertices;
	std::vector<ImDrawIdx> indices;
	vertices.reserve((std::size_t)drawData.TotalVtxCount);
	indices.reserve((std::size_t)drawData.TotalIdxCount);
	for (const ImDrawList* list : drawData.CmdLists) {
		vertices.insert(vertices.end(), list->VtxBuffer.begin(), list->VtxBuffer.end());
		indices.insert(indices.end(), list->IdxBuffer.begin(), list->IdxBuffer.end());
	}
	WriteHostBuffer(d, slot.vertices, vertices.data(), vertexBytes);
	WriteHostBuffer(d, slot.indices, indices.data(), indexBytes);

	CheckVk(d.ResetCommandBuffer(cmd, 0), "vkResetCommandBuffer");
	const VkCommandBufferBeginInfo beginInfo{
		.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
		.pNext = nullptr,
		.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
		.pInheritanceInfo = nullptr,
	};
	CheckVk(d.BeginCommandBuffer(cmd, &beginInfo), "vkBeginCommandBuffer");
	if (device_.NeedsFontUpload()) {
		device_.RecordFontUpload(cmd);
	}

	if (presentImage != VK_NULL_HANDLE) {
		// The application hands the image over in PRESENT_SRC_KHR; move it to color attachment so the pass can
		// load it. The source scope covers all earlier work on this queue (the app's rendering).
		const VkImageMemoryBarrier toAttachment{
			.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
			.pNext = nullptr,
			.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT,
			.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
			.oldLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
			.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
			.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
			.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
			.image = presentImage,
			.subresourceRange = kColorRange,
		};
		d.CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0,
							 0, nullptr, 0, nullptr, 1, &toAttachment);
	}

	const VkRenderPassBeginInfo passInfo{
		.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
		.pNext = nullptr,
		.renderPass = renderPass,
		.framebuffer = framebuffer,
		.renderArea = {.offset = {.x = 0, .y = 0}, .extent = swapchain_.extent},
		.clearValueCount = 0,
		.pClearValues = nullptr,
	};
	d.CmdBeginRenderPass(cmd, &passInfo, VK_SUBPASS_CONTENTS_INLINE);
	d.CmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_);
	const VkDescriptorSet fontSet = device_.GetFontDescriptorSet();
	d.CmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, device_.GetPipelineLayout(), 0, 1, &fontSet, 0,
							nullptr);
	const VkDeviceSize vertexOffset = 0;
	d.CmdBindVertexBuffers(cmd, 0, 1, &slot.vertices.buffer, &vertexOffset);
	d.CmdBindIndexBuffer(cmd, slot.indices.buffer, 0,
						 sizeof(ImDrawIdx) == 2 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32);

	const VkViewport viewport{
		.x = 0.0f,
		.y = 0.0f,
		.width = drawData.DisplaySize.x,
		.height = drawData.DisplaySize.y,
		.minDepth = 0.0f,
		.maxDepth = 1.0f,
	};
	d.CmdSetViewport(cmd, 0, 1, &viewport);

	// Map ImGui pixel space [DisplayPos, DisplayPos + DisplaySize] to NDC [-1, 1].
	VertexPushConstants vertexConstants{};
	vertexConstants.scale = {2.0f / drawData.DisplaySize.x, 2.0f / drawData.DisplaySize.y};
	vertexConstants.translate = {-1.0f - drawData.DisplayPos.x * vertexConstants.scale[0],
								 -1.0f - drawData.DisplayPos.y * vertexConstants.scale[1]};
	d.CmdPushConstants(cmd, device_.GetPipelineLayout(), VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(vertexConstants),
					   &vertexConstants);
	const uint32_t linearize = srgbTarget_ ? 1u : 0u;
	d.CmdPushConstants(cmd, device_.GetPipelineLayout(), VK_SHADER_STAGE_FRAGMENT_BIT, sizeof(vertexConstants),
					   sizeof(linearize), &linearize);

	// Draw each ImGui command with its clip rectangle clamped to the framebuffer.
	const float maxX = (float)swapchain_.extent.width;
	const float maxY = (float)swapchain_.extent.height;
	uint32_t globalIdxOffset = 0;
	int32_t globalVtxOffset = 0;
	for (const ImDrawList* list : drawData.CmdLists) {
		for (const ImDrawCmd& command : list->CmdBuffer) {
			if (command.UserCallback != nullptr || command.ElemCount == 0) {
				continue;
			}
			const float x0 = std::clamp(command.ClipRect.x - drawData.DisplayPos.x, 0.0f, maxX);
			const float y0 = std::clamp(command.ClipRect.y - drawData.DisplayPos.y, 0.0f, maxY);
			const float x1 = std::clamp(command.ClipRect.z - drawData.DisplayPos.x, 0.0f, maxX);
			const float y1 = std::clamp(command.ClipRect.w - drawData.DisplayPos.y, 0.0f, maxY);
			if (x1 <= x0 || y1 <= y0) {
				continue;
			}
			const VkRect2D scissor{
				.offset = {.x = (int32_t)x0, .y = (int32_t)y0},
				.extent = {.width = (uint32_t)(x1 - x0), .height = (uint32_t)(y1 - y0)},
			};
			d.CmdSetScissor(cmd, 0, 1, &scissor);
			d.CmdDrawIndexed(cmd, command.ElemCount, 1, globalIdxOffset + command.IdxOffset,
							 globalVtxOffset + (int32_t)command.VtxOffset, 0);
		}
		globalIdxOffset += (uint32_t)list->IdxBuffer.Size;
		globalVtxOffset += list->VtxBuffer.Size;
	}
	d.CmdEndRenderPass(cmd);
	CheckVk(d.EndCommandBuffer(cmd), "vkEndCommandBuffer");
}

std::optional<VkSemaphore> SwapchainOverlay::Draw(const ImDrawData& drawData, const VkQueue queue,
												  const uint32_t queueFamily, const uint32_t imageIndex,
												  const std::span<const VkSemaphore> waitSemaphores)
{
	if (imageIndex >= swapchain_.images.size()) {
		return std::nullopt;
	}

	EnsureCommandPool_(queueFamily);
	DrawSlot* const pSlot = AcquireSlot_(imageIndex);
	if (pSlot == nullptr) {
		ifr::Log(log::Level::Warn, "overlay: draw slot for image {} still busy after {} ms; skipping frame", imageIndex,
				 kSlotFenceTimeoutNs / 1'000'000);
		return std::nullopt;
	}
	RecordDraw_(*pSlot, renderPass_, framebuffers_[imageIndex], swapchain_.images[imageIndex], drawData);

	// Wait for the application's render-complete semaphores before touching the image; signal the slot
	// semaphore (the present waits on it instead) and the slot fence (CPU reuse guard).
	const DeviceDispatch& d = device_.GetDispatch();
	const std::vector<VkPipelineStageFlags> waitStages(waitSemaphores.size(), VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
	const VkSubmitInfo submitInfo{
		.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
		.pNext = nullptr,
		.waitSemaphoreCount = (uint32_t)waitSemaphores.size(),
		.pWaitSemaphores = waitSemaphores.data(),
		.pWaitDstStageMask = waitStages.data(),
		.commandBufferCount = 1,
		.pCommandBuffers = &pSlot->commandBuffer,
		.signalSemaphoreCount = 1,
		.pSignalSemaphores = &pSlot->semaphore,
	};
	CheckVk(d.QueueSubmit(queue, 1, &submitInfo, pSlot->fence), "vkQueueSubmit(overlay)");
	pSlot->inFlight = true;
	if (device_.NeedsFontUpload()) {
		device_.MarkFontUploadSubmitted();
	}
	return pSlot->semaphore;
}

bool SwapchainOverlay::DrawAugmentation(const ImDrawData& drawData, const VkQueue queue, const uint32_t queueFamily,
										const vlay::AugmentationTarget& target)
{
	if (target.format != swapchain_.format || target.extent.width != swapchain_.extent.width ||
		target.extent.height != swapchain_.extent.height) {
		return false;
	}
	const DeviceDispatch& d = device_.GetDispatch();
	EnsureCommandPool_(queueFamily);
	if (augmentSlot_.commandBuffer == VK_NULL_HANDLE) {
		InitSlot_(augmentSlot_, false);
	} else if (augmentSlot_.inFlight) {
		const VkResult status = d.GetFenceStatus(d.device, augmentSlot_.fence);
		if (status == VK_NOT_READY) {
			return false;
		}
		CheckVk(status, "vkGetFenceStatus(overlay augmentation)");
		augmentSlot_.inFlight = false;
		CheckVk(d.ResetFences(d.device, 1, &augmentSlot_.fence), "vkResetFences(overlay augmentation)");
	}
	if (augmentPass_ == VK_NULL_HANDLE) {
		augmentPass_ = CreateRenderPass_(VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
	}
	if (augmentFramebuffer_ == VK_NULL_HANDLE || augmentTargetId_ != target.id) {
		if (augmentFramebuffer_ != VK_NULL_HANDLE) {
			d.DestroyFramebuffer(d.device, augmentFramebuffer_, nullptr);
			augmentFramebuffer_ = VK_NULL_HANDLE;
		}
		const VkFramebufferCreateInfo framebufferInfo{
			.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
			.pNext = nullptr,
			.flags = 0,
			.renderPass = augmentPass_,
			.attachmentCount = 1,
			.pAttachments = &target.view,
			.width = target.extent.width,
			.height = target.extent.height,
			.layers = 1,
		};
		CheckVk(d.CreateFramebuffer(d.device, &framebufferInfo, nullptr, &augmentFramebuffer_),
				"vkCreateFramebuffer(overlay augmentation)");
		augmentTargetId_ = target.id;
	}
	RecordDraw_(augmentSlot_, augmentPass_, augmentFramebuffer_, VK_NULL_HANDLE, drawData);

	const VkSubmitInfo submitInfo{
		.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
		.pNext = nullptr,
		.waitSemaphoreCount = 0,
		.pWaitSemaphores = nullptr,
		.pWaitDstStageMask = nullptr,
		.commandBufferCount = 1,
		.pCommandBuffers = &augmentSlot_.commandBuffer,
		.signalSemaphoreCount = 0,
		.pSignalSemaphores = nullptr,
	};
	CheckVk(d.QueueSubmit(queue, 1, &submitInfo, augmentSlot_.fence), "vkQueueSubmit(overlay augmentation)");
	augmentSlot_.inFlight = true;
	if (device_.NeedsFontUpload()) {
		device_.MarkFontUploadSubmitted();
	}
	return true;
}
} // namespace pmon::lin::ovl::vk
