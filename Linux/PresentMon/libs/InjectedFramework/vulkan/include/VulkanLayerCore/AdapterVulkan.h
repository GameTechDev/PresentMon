// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <VulkanLayerCore/LayerContexts.h>

#include <vulkan/utility/vk_dispatch_table.h>
#include <vulkan/vk_layer.h>
#include <vulkan/vulkan_core.h>

#include <cstddef>
#include <span>
#include <stdexcept>
#include <string>

namespace pmon::lin::vlay {
// Helpers for adapters that create their own Vulkan objects (overlay renderer, surface inspection). Every call goes
// through the core's downstream dispatch, so it bypasses this layer and never re-enters the dispatch core.

/// A Vulkan call returned a failure the adapter cannot continue from.
class VulkanError : public std::runtime_error
{
public:
	/// Builds "<operation> failed: VkResult <result>".
	VulkanError(const std::string& operation, VkResult result);
	/// Failing VkResult.
	[[nodiscard]] VkResult GetResult() const { return result_; }
private:
	/// Failing VkResult.
	VkResult result_;
};

/// Throws VulkanError when `result` is not VK_SUCCESS (the message is built only then).
void CheckVk(VkResult result, const char* operation);

/// Downstream device dispatch for an adapter plus the device facts it needs.
struct DeviceDispatch : VkuDeviceDispatchTable
{
	/// Device the entry points belong to.
	VkDevice device = VK_NULL_HANDLE;
	/// Loader callback that installs dispatch on command buffers the adapter allocates.
	PFN_vkSetDeviceLoaderData setDeviceLoaderData = nullptr;
	/// Memory heaps/types of the physical device (for allocation type selection).
	VkPhysicalDeviceMemoryProperties memoryProperties{};
};

/// Copies the device's downstream dispatch and memory properties; throws std::runtime_error when the parent
/// instance or the loader callback is missing. Adapters verify the entry points they use with RequireDeviceFunction.
[[nodiscard]] DeviceDispatch LoadDeviceDispatch(const DeviceContext& device);

/// Throws std::runtime_error naming `name` when `function` is null.
template <class Pfn>
void RequireDeviceFunction(const Pfn function, const char* name)
{
	if (function == nullptr) {
		throw std::runtime_error(std::string("downstream vk") + name + " unavailable");
	}
}

/// Memory type index allowed by `typeBits` with all of `required`, preferring one that also has `preferred`;
/// throws when none exists.
[[nodiscard]] uint32_t FindMemoryType(const DeviceDispatch& dispatch, uint32_t typeBits, VkMemoryPropertyFlags required,
									  VkMemoryPropertyFlags preferred = 0);

/// Host-visible buffer that grows on demand.
struct HostBuffer
{
	/// Buffer handle, or null before first use.
	VkBuffer buffer = VK_NULL_HANDLE;
	/// Backing host-visible memory.
	VkDeviceMemory memory = VK_NULL_HANDLE;
	/// Current capacity in bytes.
	VkDeviceSize size = 0;
	/// Memory type is host-coherent (no flush or invalidate needed).
	bool coherent = false;
};

/// Grows `buffer` to at least `size` bytes (recreating it), preferring memory with `preferred` flags (e.g.
/// HOST_CACHED for readback); no-op when already large enough.
void EnsureHostBuffer(const DeviceDispatch& dispatch, HostBuffer& buffer, VkDeviceSize size, VkBufferUsageFlags usage,
					  VkMemoryPropertyFlags preferred = 0);
/// Copies `bytes` into `buffer` at offset 0 and flushes the mapped range.
void WriteHostBuffer(const DeviceDispatch& dispatch, const HostBuffer& buffer, const void* bytes, VkDeviceSize size);
/// Copies the first `destination.size()` bytes of `buffer` into `destination` (invalidating first when the memory
/// is not coherent). The GPU writes must be complete.
void ReadHostBuffer(const DeviceDispatch& dispatch, const HostBuffer& buffer, std::span<std::byte> destination);
/// Destroys `buffer` (safe on an empty buffer) and resets it.
void DestroyHostBuffer(const DeviceDispatch& dispatch, HostBuffer& buffer);
} // namespace pmon::lin::vlay
