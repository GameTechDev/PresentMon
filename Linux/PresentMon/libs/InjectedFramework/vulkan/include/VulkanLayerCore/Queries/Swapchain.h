// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <VulkanLayerCore/ObserveQuery.h>

#include <vulkan/utility/vk_dispatch_table.h>
#include <vulkan/vulkan_core.h>

namespace pmon::lin::vlay {
// Swapchain queries (device table). Read only: the images of a swapchain are fixed once it exists.
template <>
inline constexpr bool kObserveQuery<&VkuDeviceDispatchTable::GetSwapchainImagesKHR> = true;
} // namespace pmon::lin::vlay
