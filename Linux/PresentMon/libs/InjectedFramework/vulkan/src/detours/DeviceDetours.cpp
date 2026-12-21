// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "../CoreEvents.h"
#include "../CoreState.h"
#include "../LayerDescribeEmit.h"

#include <VulkanLayerCore/EditBuilders.h>
#include <VulkanLayerCore/IVulkanAdapter.h>
#include <VulkanLayerCore/LayerLookup.h>
#include <VulkanLayerCore/Observe.h>
#include <VulkanLayerCore/ObserveFacets.h>
#include <InjectedFramework/Log.h>

#include <CommonUtilities/diag/EventCodes.h>
#include <CommonUtilities/diag/LogFields.h>
#include <CommonUtilities/log/LogLevel.h>

#include <vulkan/utility/vk_dispatch_table.h>
#include <vulkan/vk_layer.h>
#include <vulkan/vulkan_core.h>

#include <unistd.h>

#include <format>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace pmon::lin::vlay {
using namespace util;
using F = IVulkanAdapter;

namespace {
/// Extensions `physicalDevice` exposes, or empty when the query is unavailable or fails.
std::optional<std::vector<std::string>> QueryDeviceExtensions_(const InstanceContext* instance,
															   const VkPhysicalDevice physicalDevice)
{
	if (instance == nullptr || instance->dispatch.EnumerateDeviceExtensionProperties == nullptr) {
		return std::nullopt;
	}
	uint32_t count = 0;
	if (instance->dispatch.EnumerateDeviceExtensionProperties(physicalDevice, nullptr, &count, nullptr) != VK_SUCCESS) {
		return std::nullopt;
	}
	std::vector<VkExtensionProperties> properties(count);
	const VkResult result =
		instance->dispatch.EnumerateDeviceExtensionProperties(physicalDevice, nullptr, &count, properties.data());
	if (result != VK_SUCCESS && result != VK_INCOMPLETE) {
		return std::nullopt;
	}
	std::vector<std::string> names;
	names.reserve(count);
	for (uint32_t i = 0; i < count; ++i) {
		names.emplace_back(properties[i].extensionName);
	}
	return names;
}
} // namespace

/// Intercepts vkCreateDevice: advances the loader chain, applies adapter device edits, calls downstream, builds
/// the device snapshot (identity, dispatch table, queue families), and notifies adapters.
VKAPI_ATTR VkResult VKAPI_CALL DetourCreateDevice(VkPhysicalDevice physicalDevice,
												  const VkDeviceCreateInfo* pCreateInfo,
												  const VkAllocationCallbacks* pAllocator, VkDevice* pDevice)
{
	if (pCreateInfo == nullptr || pDevice == nullptr) {
		ifr::Log(log::Level::Error, "vkCreateDevice: pCreateInfo or pDevice is null");
		return VK_ERROR_INITIALIZATION_FAILED;
	}
	VkLayerDeviceCreateInfo* pLinkInfo = FindLoaderLink<VkLayerDeviceCreateInfo>(
		pCreateInfo->pNext, VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO, VK_LAYER_LINK_INFO);
	if (pLinkInfo == nullptr || pLinkInfo->u.pLayerInfo == nullptr) {
		ifr::Log(log::Level::Error, "vkCreateDevice: missing VK_LAYER_LINK_INFO in pNext chain");
		return VK_ERROR_INITIALIZATION_FAILED;
	}
	const auto nextGipa = pLinkInfo->u.pLayerInfo->pfnNextGetInstanceProcAddr;
	const auto nextGdpa = pLinkInfo->u.pLayerInfo->pfnNextGetDeviceProcAddr;
	pLinkInfo->u.pLayerInfo = pLinkInfo->u.pLayerInfo->pNext;

	CoreState& state = CoreState::Get();
	const std::shared_ptr<const InstanceContext> instance = state.FindInstanceForPhysicalDevice(physicalDevice);
	auto pfnCreateDevice = reinterpret_cast<PFN_vkCreateDevice>(nextGipa(VK_NULL_HANDLE, "vkCreateDevice"));
	if (pfnCreateDevice == nullptr && instance) {
		// Some chains only resolve vkCreateDevice through the parent instance.
		pfnCreateDevice = instance->dispatch.CreateDevice;
	}
	if (pfnCreateDevice == nullptr) {
		ifr::Log(log::Level::Error, "vkCreateDevice: could not resolve downstream vkCreateDevice");
		return VK_ERROR_INITIALIZATION_FAILED;
	}

	// Device-create edits, only when an adapter subscribed: the supported-extension query costs downstream calls.
	const std::shared_ptr<const AdapterRegistry> registry = state.Registry();
	const bool editsSubscribed = registry && registry->IsSubscribed(HookKeyOf<&F::MutateDeviceCreateInfo>());
	DeviceCreateBuilder builder(*pCreateInfo, editsSubscribed ? QueryDeviceExtensions_(instance.get(), physicalDevice)
															  : std::nullopt);
	if (editsSubscribed) {
		const PhysicalDeviceContext physical{.physicalDevice = physicalDevice, .instance = instance};
		registry->ForEachSubscriber<&F::MutateDeviceCreateInfo>(
			[&](IVulkanAdapter& adapter, const std::string& name) {
				DeviceCreateEdit edit(builder, name);
				adapter.MutateDeviceCreateInfo(physical, edit);
			},
			FanOutOrder::Registration);
		LogEditRecords(builder.Records(), "MutateDeviceCreateInfo");
	}
	const VkDeviceCreateInfo createInfo = builder.BuildCreateInfo();
	if (const VkResult result = pfnCreateDevice(physicalDevice, &createInfo, pAllocator, pDevice);
		result != VK_SUCCESS) {
		ifr::Log(log::Level::Warn, "vkCreateDevice: downstream returned {}", (int)result);
		return result;
	}

	// Build the adapter-facing snapshot: identity, downstream dispatch, loader callback, queue families.
	auto context = std::make_shared<DeviceContext>();
	context->id = state.AllocateContextId();
	context->device = *pDevice;
	context->physicalDevice = physicalDevice;
	context->instance = instance;
	context->getDeviceProcAddr = nextGdpa;
	vkuInitDeviceDispatchTable(*pDevice, &context->dispatch, nextGdpa);
	context->enabledExtensions = builder.EnabledExtensions();
	if (const auto* pLoaderData = FindLoaderLink<VkLayerDeviceCreateInfo>(
			pCreateInfo->pNext, VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO, VK_LOADER_DATA_CALLBACK);
		pLoaderData != nullptr) {
		context->setDeviceLoaderData = pLoaderData->u.pfnSetDeviceLoaderData;
	}
	if (instance) {
		if (instance->dispatch.GetPhysicalDeviceProperties != nullptr) {
			VkPhysicalDeviceProperties properties{};
			instance->dispatch.GetPhysicalDeviceProperties(physicalDevice, &properties);
			context->deviceName = properties.deviceName;
		}
		if (instance->dispatch.GetPhysicalDeviceQueueFamilyProperties != nullptr) {
			uint32_t familyCount = 0;
			instance->dispatch.GetPhysicalDeviceQueueFamilyProperties(physicalDevice, &familyCount, nullptr);
			context->queueFamilies.resize(familyCount);
			instance->dispatch.GetPhysicalDeviceQueueFamilyProperties(physicalDevice, &familyCount,
																	  context->queueFamilies.data());
			context->queueFamilies.resize(familyCount);
		}
	}
	if (context->queueFamilies.empty()) {
		ifr::Log(log::Level::Warn, "VkDevice {}: queue family properties unavailable (instance routing unknown)",
				 static_cast<void*>(*pDevice));
	}
	state.AddDevice(context);

	ifr::LogEvent(
		log::Level::Info, diag::kCtxObserved,
		diag::LogFields{}
			.Add("context_id", context->id)
			.Add("device_name", context->deviceName)
			.Add("handle", std::format("{}", static_cast<void*>(*pDevice)))
			.Add("pid", (int)getpid())
			.Add("queue_families", context->queueFamilies.size())
			.Add("set_device_loader_data", context->setDeviceLoaderData != nullptr)
			.Add("adapters", registry ? registry->AdapterCount() : 0),
		"VkDevice {} created on \"{}\" (pid {}, context {}); vkQueuePresentKHR {}, SetDeviceLoaderData {}, {} "
		"queue families, {} layer adapter(s)",
		static_cast<void*>(*pDevice), context->deviceName, (int)getpid(), context->id,
		context->dispatch.QueuePresentKHR != nullptr ? "hooked" : "unavailable",
		context->setDeviceLoaderData != nullptr ? "available" : "missing", context->queueFamilies.size(),
		registry ? registry->AdapterCount() : 0);
	EmitLayerDescribe(registry.get(), context.get(), "device_created");
	if (registry) {
		registry->Dispatch<&F::LifecycleDeviceCreated>(FanOutOrder::Registration, *context);
	}
	return VK_SUCCESS;
}

/// Notifies adapters, forwards vkDestroyDevice, and drops the device with its queues and leaked swapchains.
VKAPI_ATTR void VKAPI_CALL DetourDestroyDevice(VkDevice device, const VkAllocationCallbacks* pAllocator)
{
	if (device == VK_NULL_HANDLE) {
		return;
	}
	CoreState& state = CoreState::Get();
	const std::shared_ptr<const DeviceContext> context = state.FindDevice(device);
	if (!context) {
		ifr::Log(log::Level::Warn, "vkDestroyDevice: no downstream dispatch for device {}", static_cast<void*>(device));
		return;
	}
	// Swapchains the application leaked are children of the device: retire them first so adapters release
	// per-swapchain resources while the device still exists, exactly as for vkDestroySwapchainKHR.
	const auto registry = state.Registry();
	for (const RetiredSwapchain& leaked : state.RemoveDeviceSwapchains(device)) {
		// Adapters only hear about swapchains created through the layer.
		if (registry && leaked.context) {
			registry->Dispatch<&F::LifecycleSwapchainDestroying>(FanOutOrder::Reverse, *context, *leaked.context);
		}
		// Destroy observers see a synthetic destroy of each leaked swapchain (Before then After, no allocator): the
		// device teardown destroys it, and no downstream swapchain call is made for it here.
		const ObserveFacets facets{.swapchain = leaked.context.get()};
		const VkAllocationCallbacks* noAllocator = nullptr;
		ObserveCommand<&VkuDeviceDispatchTable::DestroySwapchainKHR>::RunBefore(*context, &facets, device,
																				leaked.swapchain, noAllocator);
		ObserveCommand<&VkuDeviceDispatchTable::DestroySwapchainKHR>::RunAfter(*context, &facets, device,
																			   leaked.swapchain, noAllocator);
		LogSurfaceDestroyed(leaked, true);
	}
	if (registry) {
		registry->Dispatch<&F::LifecycleDeviceDestroying>(FanOutOrder::Reverse, *context);
	}
	// The dispatch key lives in the handle, which is freed by the downstream destroy: read it first.
	void* const dispatchKey = DispatchKey(device);
	if (context->dispatch.DestroyDevice != nullptr) {
		context->dispatch.DestroyDevice(device, pAllocator);
	}
	const std::size_t erasedQueues = state.RemoveDevice(device, dispatchKey);
	ifr::LogEvent(log::Level::Info, diag::kCtxDestroyed,
				  diag::LogFields{}
					  .Add("context_id", context->id)
					  .Add("handle", std::format("{}", static_cast<void*>(device)))
					  .Add("queues", erasedQueues),
				  "VkDevice {} (context {}) destroyed, along with {} queue(s)", static_cast<void*>(device), context->id,
				  erasedQueues);
}
} // namespace pmon::lin::vlay
