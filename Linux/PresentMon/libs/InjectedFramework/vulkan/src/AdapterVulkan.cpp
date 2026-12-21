// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <VulkanLayerCore/AdapterVulkan.h>

#include <cstring>
#include <format>

namespace pmon::lin::vlay {
VulkanError::VulkanError(const std::string& operation, const VkResult result)
	: std::runtime_error(std::format("{} failed: VkResult {}", operation, (int)result))
	, result_(result)
{}

void CheckVk(const VkResult result, const char* operation)
{
	if (result != VK_SUCCESS) {
		throw VulkanError(operation, result);
	}
}

DeviceDispatch LoadDeviceDispatch(const DeviceContext& device)
{
	if (!device.instance || device.instance->dispatch.GetPhysicalDeviceMemoryProperties == nullptr) {
		throw std::runtime_error("device has no parent instance with vkGetPhysicalDeviceMemoryProperties");
	}
	if (device.setDeviceLoaderData == nullptr) {
		throw std::runtime_error("loader did not provide SetDeviceLoaderData");
	}
	DeviceDispatch dispatch;
	static_cast<VkuDeviceDispatchTable&>(dispatch) = device.dispatch;
	dispatch.device = device.device;
	dispatch.setDeviceLoaderData = device.setDeviceLoaderData;
	device.instance->dispatch.GetPhysicalDeviceMemoryProperties(device.physicalDevice, &dispatch.memoryProperties);
	return dispatch;
}

uint32_t FindMemoryType(const DeviceDispatch& dispatch, const uint32_t typeBits, const VkMemoryPropertyFlags required,
						const VkMemoryPropertyFlags preferred)
{
	for (const VkMemoryPropertyFlags wanted : {required | preferred, required}) {
		for (uint32_t i = 0; i < dispatch.memoryProperties.memoryTypeCount; ++i) {
			if ((typeBits & (1u << i)) != 0 &&
				(dispatch.memoryProperties.memoryTypes[i].propertyFlags & wanted) == wanted) {
				return i;
			}
		}
	}
	throw std::runtime_error(std::format("no memory type for bits 0x{:x} with flags 0x{:x}", typeBits, required));
}

void EnsureHostBuffer(const DeviceDispatch& dispatch, HostBuffer& buffer, const VkDeviceSize size,
					  const VkBufferUsageFlags usage, const VkMemoryPropertyFlags preferred)
{
	if (buffer.buffer != VK_NULL_HANDLE && buffer.size >= size) {
		return;
	}
	DestroyHostBuffer(dispatch, buffer);

	const VkBufferCreateInfo bufferInfo{
		.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
		.pNext = nullptr,
		.flags = 0,
		.size = size,
		.usage = usage,
		.sharingMode = VK_SHARING_MODE_EXCLUSIVE,
		.queueFamilyIndexCount = 0,
		.pQueueFamilyIndices = nullptr,
	};
	CheckVk(dispatch.CreateBuffer(dispatch.device, &bufferInfo, nullptr, &buffer.buffer), "vkCreateBuffer");

	VkMemoryRequirements requirements{};
	dispatch.GetBufferMemoryRequirements(dispatch.device, buffer.buffer, &requirements);
	const uint32_t typeIndex =
		FindMemoryType(dispatch, requirements.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, preferred);
	const VkMemoryAllocateInfo allocInfo{
		.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
		.pNext = nullptr,
		.allocationSize = requirements.size,
		.memoryTypeIndex = typeIndex,
	};
	CheckVk(dispatch.AllocateMemory(dispatch.device, &allocInfo, nullptr, &buffer.memory), "vkAllocateMemory");
	CheckVk(dispatch.BindBufferMemory(dispatch.device, buffer.buffer, buffer.memory, 0), "vkBindBufferMemory");
	buffer.size = size;
	buffer.coherent =
		(dispatch.memoryProperties.memoryTypes[typeIndex].propertyFlags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) != 0;
}

void WriteHostBuffer(const DeviceDispatch& dispatch, const HostBuffer& buffer, const void* bytes,
					 const VkDeviceSize size)
{
	void* mapped = nullptr;
	CheckVk(dispatch.MapMemory(dispatch.device, buffer.memory, 0, VK_WHOLE_SIZE, 0, &mapped), "vkMapMemory");
	std::memcpy(mapped, bytes, (std::size_t)size);
	VkResult flushResult = VK_SUCCESS;
	if (!buffer.coherent) {
		const VkMappedMemoryRange range{
			.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
			.pNext = nullptr,
			.memory = buffer.memory,
			.offset = 0,
			.size = VK_WHOLE_SIZE,
		};
		flushResult = dispatch.FlushMappedMemoryRanges(dispatch.device, 1, &range);
	}
	dispatch.UnmapMemory(dispatch.device, buffer.memory);
	CheckVk(flushResult, "vkFlushMappedMemoryRanges");
}

void ReadHostBuffer(const DeviceDispatch& dispatch, const HostBuffer& buffer, const std::span<std::byte> destination)
{
	void* mapped = nullptr;
	CheckVk(dispatch.MapMemory(dispatch.device, buffer.memory, 0, VK_WHOLE_SIZE, 0, &mapped), "vkMapMemory");
	if (!buffer.coherent) {
		const VkMappedMemoryRange range{
			.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
			.pNext = nullptr,
			.memory = buffer.memory,
			.offset = 0,
			.size = VK_WHOLE_SIZE,
		};
		if (const VkResult result = dispatch.InvalidateMappedMemoryRanges(dispatch.device, 1, &range);
			result != VK_SUCCESS) {
			dispatch.UnmapMemory(dispatch.device, buffer.memory);
			CheckVk(result, "vkInvalidateMappedMemoryRanges");
		}
	}
	std::memcpy(destination.data(), mapped, destination.size());
	dispatch.UnmapMemory(dispatch.device, buffer.memory);
}

void DestroyHostBuffer(const DeviceDispatch& dispatch, HostBuffer& buffer)
{
	if (buffer.buffer != VK_NULL_HANDLE) {
		dispatch.DestroyBuffer(dispatch.device, buffer.buffer, nullptr);
	}
	if (buffer.memory != VK_NULL_HANDLE) {
		dispatch.FreeMemory(dispatch.device, buffer.memory, nullptr);
	}
	buffer = {};
}
} // namespace pmon::lin::vlay
