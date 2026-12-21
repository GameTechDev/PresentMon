// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <VulkanLayerCore/AdapterVulkan.h>
#include <VulkanLayerCore/LayerContexts.h>

// Downstream device entry points the overlay renderer requires (verified non-null when a device is loaded).
#define PMON_OVL_DEVICE_FUNCTIONS(X)                                                                                   \
	X(AllocateCommandBuffers)                                                                                          \
	X(AllocateDescriptorSets)                                                                                          \
	X(AllocateMemory)                                                                                                  \
	X(BeginCommandBuffer)                                                                                              \
	X(BindBufferMemory)                                                                                                \
	X(BindImageMemory)                                                                                                 \
	X(CmdBeginRenderPass)                                                                                              \
	X(CmdBindDescriptorSets)                                                                                           \
	X(CmdBindIndexBuffer)                                                                                              \
	X(CmdBindPipeline)                                                                                                 \
	X(CmdBindVertexBuffers)                                                                                            \
	X(CmdCopyBufferToImage)                                                                                            \
	X(CmdDrawIndexed)                                                                                                  \
	X(CmdEndRenderPass)                                                                                                \
	X(CmdPipelineBarrier)                                                                                              \
	X(CmdPushConstants)                                                                                                \
	X(CmdSetScissor)                                                                                                   \
	X(CmdSetViewport)                                                                                                  \
	X(CreateBuffer)                                                                                                    \
	X(CreateCommandPool)                                                                                               \
	X(CreateDescriptorPool)                                                                                            \
	X(CreateDescriptorSetLayout)                                                                                       \
	X(CreateFence)                                                                                                     \
	X(CreateFramebuffer)                                                                                               \
	X(CreateGraphicsPipelines)                                                                                         \
	X(CreateImage)                                                                                                     \
	X(CreateImageView)                                                                                                 \
	X(CreatePipelineLayout)                                                                                            \
	X(CreateRenderPass)                                                                                                \
	X(CreateSampler)                                                                                                   \
	X(CreateSemaphore)                                                                                                 \
	X(CreateShaderModule)                                                                                              \
	X(DestroyBuffer)                                                                                                   \
	X(DestroyCommandPool)                                                                                              \
	X(DestroyDescriptorPool)                                                                                           \
	X(DestroyDescriptorSetLayout)                                                                                      \
	X(DestroyFence)                                                                                                    \
	X(DestroyFramebuffer)                                                                                              \
	X(DestroyImage)                                                                                                    \
	X(DestroyImageView)                                                                                                \
	X(DestroyPipeline)                                                                                                 \
	X(DestroyPipelineLayout)                                                                                           \
	X(DestroyRenderPass)                                                                                               \
	X(DestroySampler)                                                                                                  \
	X(DestroySemaphore)                                                                                                \
	X(DestroyShaderModule)                                                                                             \
	X(EndCommandBuffer)                                                                                                \
	X(FlushMappedMemoryRanges)                                                                                         \
	X(FreeCommandBuffers)                                                                                              \
	X(FreeMemory)                                                                                                      \
	X(GetBufferMemoryRequirements)                                                                                     \
	X(GetFenceStatus)                                                                                                  \
	X(GetImageMemoryRequirements)                                                                                      \
	X(MapMemory)                                                                                                       \
	X(QueueSubmit)                                                                                                     \
	X(ResetCommandBuffer)                                                                                              \
	X(ResetFences)                                                                                                     \
	X(UnmapMemory)                                                                                                     \
	X(UpdateDescriptorSets)                                                                                            \
	X(WaitForFences)

namespace pmon::lin::ovl::vk {
using vlay::CheckVk;
using vlay::DestroyHostBuffer;
using vlay::DeviceDispatch;
using vlay::EnsureHostBuffer;
using vlay::FindMemoryType;
using vlay::HostBuffer;
using vlay::WriteHostBuffer;

/// The device's downstream dispatch with every PMON_OVL_DEVICE_FUNCTIONS entry verified; throws
/// std::runtime_error naming the first missing one.
[[nodiscard]] DeviceDispatch LoadOverlayDispatch(const vlay::DeviceContext& device);

/// Full single-mip, single-layer color subresource.
inline constexpr VkImageSubresourceRange kColorRange{
	.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
	.baseMipLevel = 0,
	.levelCount = 1,
	.baseArrayLayer = 0,
	.layerCount = 1,
};
} // namespace pmon::lin::ovl::vk
