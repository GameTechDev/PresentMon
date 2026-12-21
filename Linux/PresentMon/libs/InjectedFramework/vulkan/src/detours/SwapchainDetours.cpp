// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "../CoreEvents.h"
#include "../CoreState.h"

#include <VulkanLayerCore/EditBuilders.h>
#include <VulkanLayerCore/IVulkanAdapter.h>
#include <VulkanLayerCore/Observe.h>
#include <VulkanLayerCore/ObserveFacets.h>
#include <InjectedFramework/Log.h>

#include <CommonUtilities/diag/EventCodes.h>
#include <CommonUtilities/diag/LogFields.h>
#include <CommonUtilities/log/LogLevel.h>

#include <vulkan/vulkan_core.h>

#include <algorithm>
#include <format>
#include <memory>
#include <optional>
#include <string>

namespace pmon::lin::vlay {
using namespace util;
using F = IVulkanAdapter;

namespace {
/// Surface `supportedUsageFlags`, or empty when the capability query is unavailable or fails.
std::optional<VkImageUsageFlags> QuerySupportedUsage_(const DeviceContext& device, const VkSurfaceKHR surface)
{
	if (!device.instance || device.instance->dispatch.GetPhysicalDeviceSurfaceCapabilitiesKHR == nullptr) {
		return std::nullopt;
	}
	VkSurfaceCapabilitiesKHR capabilities{};
	if (device.instance->dispatch.GetPhysicalDeviceSurfaceCapabilitiesKHR(device.physicalDevice, surface,
																		  &capabilities) != VK_SUCCESS) {
		return std::nullopt;
	}
	return capabilities.supportedUsageFlags;
}
} // namespace

/// Applies adapter swapchain edits, forwards creation, queries images, assigns the surface identity, notifies
/// adapters, then runs the observers (Before before the edits, After with the swapchain facet on success).
VKAPI_ATTR VkResult VKAPI_CALL DetourCreateSwapchainKHR(VkDevice device, const VkSwapchainCreateInfoKHR* pCreateInfo,
														const VkAllocationCallbacks* pAllocator,
														VkSwapchainKHR* pSwapchain)
{
	CoreState& state = CoreState::Get();
	const auto context = state.FindDevice(device);
	if (!context || context->dispatch.CreateSwapchainKHR == nullptr || pCreateInfo == nullptr) {
		ifr::Log(log::Level::Error, "vkCreateSwapchainKHR: missing downstream dispatch for device {}",
				 static_cast<void*>(device));
		return VK_ERROR_INITIALIZATION_FAILED;
	}

	// Before observers see the application's create info, ahead of any edit. No facet yet: the swapchain is not made.
	ObserveCommand<&VkuDeviceDispatchTable::CreateSwapchainKHR>::RunBefore(*context, nullptr, device, pCreateInfo,
																		   pAllocator, pSwapchain);

	// Swapchain edits, only when an adapter subscribed: validating usage costs a surface-capability query.
	const std::shared_ptr<const AdapterRegistry> registry = state.Registry();
	const bool editsSubscribed = registry && registry->IsSubscribed(HookKeyOf<&F::MutateSwapchainCreateInfo>());
	SwapchainCreateBuilder builder(*pCreateInfo, editsSubscribed ? QuerySupportedUsage_(*context, pCreateInfo->surface)
																 : std::nullopt);
	if (editsSubscribed) {
		registry->ForEachSubscriber<&F::MutateSwapchainCreateInfo>(
			[&](IVulkanAdapter& adapter, const std::string& name) {
				SwapchainCreateEdit edit(builder, name);
				adapter.MutateSwapchainCreateInfo(*context, edit);
			},
			FanOutOrder::Registration);
		LogEditRecords(builder.Records(), "MutateSwapchainCreateInfo");
	}
	const VkSwapchainCreateInfoKHR& createInfo = builder.Info();
	const VkResult result = context->dispatch.CreateSwapchainKHR(device, &createInfo, pAllocator, pSwapchain);
	if (result != VK_SUCCESS) {
		ifr::Log(log::Level::Warn, "vkCreateSwapchainKHR: downstream returned {}", (int)result);
		ObserveCommand<&VkuDeviceDispatchTable::CreateSwapchainKHR>::RunAfter(*context, nullptr, result, device,
																			  pCreateInfo, pAllocator, pSwapchain);
		return result;
	}

	auto swapchain = std::make_shared<SwapchainContext>(SwapchainContext{
		.surfaceId = state.AllocateSurfaceId(),
		.contextId = context->id,
		.swapchain = *pSwapchain,
		.device = device,
		.format = createInfo.imageFormat,
		.colorSpace = createInfo.imageColorSpace,
		.extent = createInfo.imageExtent,
		.imageUsage = createInfo.imageUsage,
		.createFlags = createInfo.flags,
		.images = {},
	});
	// Query presentable images up front so adapters can build per-image resources without re-entering the app.
	if (context->dispatch.GetSwapchainImagesKHR != nullptr) {
		uint32_t imageCount = 0;
		if (context->dispatch.GetSwapchainImagesKHR(device, *pSwapchain, &imageCount, nullptr) == VK_SUCCESS) {
			swapchain->images.resize(imageCount);
			if (const VkResult imagesResult =
					context->dispatch.GetSwapchainImagesKHR(device, *pSwapchain, &imageCount, swapchain->images.data());
				imagesResult != VK_SUCCESS && imagesResult != VK_INCOMPLETE) {
				ifr::Log(log::Level::Warn, "vkGetSwapchainImagesKHR returned {} for swapchain 0x{:x}",
						 (int)imagesResult, reinterpret_cast<uint64_t>(*pSwapchain));
				swapchain->images.clear();
			}
			swapchain->images.resize(std::min<std::size_t>(imageCount, swapchain->images.size()));
		}
	}
	state.AddSwapchain(swapchain);

	ifr::LogEvent(log::Level::Info, diag::kSurfaceObserved,
				  diag::LogFields{}
					  .Add("surface_id", swapchain->surfaceId)
					  .Add("context_id", swapchain->contextId)
					  .Add("width", swapchain->extent.width)
					  .Add("height", swapchain->extent.height)
					  .Add("format", (int)swapchain->format)
					  .Add("images", swapchain->images.size())
					  .Add("usage", std::format("0x{:x}", swapchain->imageUsage))
					  .Add("handle", std::format("0x{:x}", reinterpret_cast<uint64_t>(*pSwapchain))),
				  "swapchain 0x{:x} created as surface {} on context {}: format={} extent={}x{} images={} usage=0x{:x}",
				  reinterpret_cast<uint64_t>(*pSwapchain), swapchain->surfaceId, swapchain->contextId,
				  (int)swapchain->format, swapchain->extent.width, swapchain->extent.height, swapchain->images.size(),
				  swapchain->imageUsage);
	const ObserveFacets facets{.swapchain = swapchain.get()};
	ObserveCommand<&VkuDeviceDispatchTable::CreateSwapchainKHR>::RunAfter(*context, &facets, result, device,
																		  pCreateInfo, pAllocator, pSwapchain);
	return result;
}

/// Retires the surface identity, notifies adapters, runs the Before observers (reverse order), forwards swapchain
/// destruction, then runs the After observers.
VKAPI_ATTR void VKAPI_CALL DetourDestroySwapchainKHR(VkDevice device, VkSwapchainKHR swapchain,
													 const VkAllocationCallbacks* pAllocator)
{
	CoreState& state = CoreState::Get();
	const auto context = state.FindDevice(device);
	if (!context || context->dispatch.DestroySwapchainKHR == nullptr) {
		ifr::Log(log::Level::Error, "vkDestroySwapchainKHR: missing downstream dispatch for device {}",
				 static_cast<void*>(device));
		return;
	}
	std::optional<RetiredSwapchain> retired;
	if (swapchain != VK_NULL_HANDLE) {
		retired = state.RemoveSwapchain(swapchain);
		// Adapters only hear about swapchains they saw created.
		if (retired && retired->context) {
			if (const auto registry = state.Registry(); registry) {
				registry->Dispatch<&F::LifecycleSwapchainDestroying>(FanOutOrder::Reverse, *context, *retired->context);
			}
		}
	}
	// Before observers run for every call, tracked or not; the facet is the swapchain the core retired (null when it
	// never saw the swapchain created, or the handle is null).
	const ObserveFacets facets{.swapchain = retired && retired->context ? retired->context.get() : nullptr};
	ObserveCommand<&VkuDeviceDispatchTable::DestroySwapchainKHR>::RunBefore(*context, &facets, device, swapchain,
																			pAllocator);
	if (retired) {
		LogSurfaceDestroyed(*retired, false);
	}
	context->dispatch.DestroySwapchainKHR(device, swapchain, pAllocator);
	ObserveCommand<&VkuDeviceDispatchTable::DestroySwapchainKHR>::RunAfter(*context, &facets, device, swapchain,
																		   pAllocator);
}
} // namespace pmon::lin::vlay
