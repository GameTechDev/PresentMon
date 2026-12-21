// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <VulkanLayerCore/ObserveQuery.h>

#include <vulkan/utility/vk_dispatch_table.h>
#include <vulkan/vulkan_core.h>

namespace pmon::lin::vlay {
// Physical device queries (instance table). Read only: the properties and families a physical device reports.
template <>
inline constexpr bool kObserveQuery<&VkuInstanceDispatchTable::GetPhysicalDeviceProperties> = true;
template <>
inline constexpr bool kObserveQuery<&VkuInstanceDispatchTable::GetPhysicalDeviceMemoryProperties> = true;
template <>
inline constexpr bool kObserveQuery<&VkuInstanceDispatchTable::GetPhysicalDeviceQueueFamilyProperties> = true;
} // namespace pmon::lin::vlay
