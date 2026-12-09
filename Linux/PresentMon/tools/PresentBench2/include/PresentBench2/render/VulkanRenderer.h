// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <PresentBench2/Backend.h>
#include <PresentBench2/Config.h>
#include <PresentBench2/wsi/BenchWindow.h>

#include <vulkan/vulkan_core.h>

#include <memory>

namespace pmon::lin::pb2 {
/// Selects a supported standard composite-alpha mode, preferring opaque.
/// Throws when the surface reports no recognized composite-alpha mode.
[[nodiscard]] VkCompositeAlphaFlagBitsKHR SelectCompositeAlpha(VkCompositeAlphaFlagsKHR supportedModes);

/// Creates the Vulkan renderer bound to an existing bench window.
[[nodiscard]] std::unique_ptr<IRenderBackend> CreateVulkanRenderer(IBenchWindow& window, const BenchConfig& config);
} // namespace pmon::lin::pb2
