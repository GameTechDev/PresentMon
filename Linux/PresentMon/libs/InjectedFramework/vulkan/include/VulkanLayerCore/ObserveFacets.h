// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <VulkanLayerCore/LayerContexts.h>
#include <VulkanLayerCore/PresentContext.h>

namespace pmon::lin::vlay {
/// Core-owned state an observe handler may read beyond the command's arguments. The core fills a facet only when it
/// knows the object the call is about; a null facet means "not known", never "none". The pointers are valid only
/// while the handler runs: a handler that keeps anything copies it.
struct ObserveFacets
{
	/// The present batch of a vkQueuePresentKHR call (serials, surface ids, downstream timing). Null for every other
	/// command, and for a present the core did not route.
	const PresentContext* present = nullptr;
	/// The swapchain of a vkCreateSwapchainKHR or vkDestroySwapchainKHR call: the effective facts after edits on
	/// create, and the facts the core recorded at creation on destroy. Null when the core never saw the swapchain
	/// created (including swapchains first seen at present), for the handle VK_NULL_HANDLE, and before a create
	/// has succeeded.
	const SwapchainContext* swapchain = nullptr;
};
} // namespace pmon::lin::vlay
