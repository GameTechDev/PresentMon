// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

// Fake loader chain for the layer core tests: a downstream driver the layer calls through, the loader's link
// structures, and spy/throwing adapters. Included by every test that drives the layer through its entry points.

#include <VulkanLayerCore/EditBuilders.h>
#include <VulkanLayerCore/HookSet.h>
#include <VulkanLayerCore/IVulkanAdapter.h>
#include <VulkanLayerCore/LayerEntrypoints.h>
#include <VulkanLayerCore/PresentContext.h>

#include <catch2/catch_test_macros.hpp>

#include <vulkan/vk_layer.h>
#include <vulkan/vulkan_core.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace vlaytest {
namespace vlay = pmon::lin::vlay;
using namespace std::string_literals;
using F = vlay::IVulkanAdapter;

/// Stand-in for a loader-managed dispatchable object: the first pointer word is the loader dispatch slot.
struct FakeDispatchable
{
	/// Loader dispatch pointer (what the layer core keys instances/devices by).
	void* loaderDispatch = nullptr;
};

/// Returns a handle of type `T` aliasing `object`.
template <typename T>
T AsHandle(FakeDispatchable& object)
{
	return reinterpret_cast<T>(&object);
}

/// Distinct addresses used as loader dispatch slots.
inline std::array<int, 3> gDispatchSlots{};

/// State of the fake downstream driver (next element of the loader chain).
struct FakeDriver
{
	FakeDispatchable instance{&gDispatchSlots[0]};
	FakeDispatchable physicalDevice{&gDispatchSlots[1]};
	FakeDispatchable device{&gDispatchSlots[2]};
	/// Two queues of one device; the loader gives them the device dispatch slot via SetDeviceLoaderData.
	std::array<FakeDispatchable, 2> queues{};
	std::array<VkImage, 3> images{reinterpret_cast<VkImage>(0x1001), reinterpret_cast<VkImage>(0x1002),
								  reinterpret_cast<VkImage>(0x1003)};
	/// Handle every swapchain creation returns (drivers reuse handle values after destruction).
	VkSwapchainKHR swapchain = reinterpret_cast<VkSwapchainKHR>(0x2001);
	/// Result every swapchain creation returns; a non-success result leaves the handle unset (the failure path).
	VkResult createResult = VK_SUCCESS;
	/// Usage the fake surface supports.
	VkImageUsageFlags supportedUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
	/// Extensions the fake physical device exposes.
	std::vector<std::string> deviceExtensions{"VK_KHR_swapchain", "VK_EXT_fake_supported"};
	/// Extensions the driver saw enabled at device creation.
	std::vector<std::string> createdExtensions;
	/// Image usage the driver saw at swapchain creation (after adapter edits).
	VkImageUsageFlags createdUsage = 0;
	/// Wait semaphores the driver saw at present.
	std::vector<VkSemaphore> presentWaits;
	/// sTypes of the present info pNext chain the driver saw, in order.
	std::vector<VkStructureType> presentChain;
	/// Present ids read through VkPresentIdKHR::pPresentIds at present time (after the adapters' hooks returned).
	std::vector<uint64_t> presentIds;
	/// When true the instance-level proc addr also exposes device commands (as for an instance whose physical
	/// devices support VK_KHR_swapchain); false models one that does not.
	bool instanceExposesDeviceCommands = false;
	/// When false the device-level proc addr does not expose vkQueuePresentKHR.
	bool deviceExposesPresent = true;
	/// When true the fake vkDestroyDevice clears the device handle's loader dispatch word, as freed memory reused by
	/// the allocator would read back; detects any read of the handle after the downstream destroy.
	bool poisonDeviceHandleOnDestroy = false;
	/// Queue the driver saw at present.
	VkQueue presentQueue = VK_NULL_HANDLE;
	/// Downstream calls in order, for teardown ordering assertions.
	std::vector<std::string> calls;
	/// Extra downstream device commands by name (tests add the commands they route through the layer); checked
	/// before the built-in ones.
	std::map<std::string, PFN_vkVoidFunction> extraDeviceCommands;
};

/// Single fake driver shared with the C-style downstream callbacks.
inline FakeDriver* gDriver = nullptr;

inline VKAPI_ATTR VkResult VKAPI_CALL FakeCreateInstance(const VkInstanceCreateInfo*, const VkAllocationCallbacks*,
														 VkInstance* pInstance)
{
	*pInstance = AsHandle<VkInstance>(gDriver->instance);
	return VK_SUCCESS;
}

inline VKAPI_ATTR void VKAPI_CALL FakeDestroyInstance(VkInstance, const VkAllocationCallbacks*)
{
	gDriver->calls.push_back("vkDestroyInstance");
}

inline VKAPI_ATTR VkResult VKAPI_CALL FakeEnumeratePhysicalDevices(VkInstance, uint32_t* pCount,
																   VkPhysicalDevice* pDevices)
{
	if (pDevices != nullptr) {
		pDevices[0] = AsHandle<VkPhysicalDevice>(gDriver->physicalDevice);
	}
	*pCount = 1;
	return VK_SUCCESS;
}

inline VKAPI_ATTR VkResult VKAPI_CALL FakeEnumeratePhysicalDeviceGroups(VkInstance, uint32_t* pCount,
																		VkPhysicalDeviceGroupProperties* pGroups)
{
	if (pGroups != nullptr) {
		pGroups[0].physicalDeviceCount = 1;
		pGroups[0].physicalDevices[0] = AsHandle<VkPhysicalDevice>(gDriver->physicalDevice);
		pGroups[0].subsetAllocation = VK_FALSE;
	}
	*pCount = 1;
	return VK_SUCCESS;
}

inline VKAPI_ATTR void VKAPI_CALL FakeGetPhysicalDeviceProperties(VkPhysicalDevice,
																  VkPhysicalDeviceProperties* pProperties)
{
	*pProperties = {};
	std::strncpy(pProperties->deviceName, "Fake GPU", VK_MAX_PHYSICAL_DEVICE_NAME_SIZE - 1);
}

inline VKAPI_ATTR void VKAPI_CALL FakeGetQueueFamilyProperties(VkPhysicalDevice, uint32_t* pCount,
															   VkQueueFamilyProperties* pProperties)
{
	if (pProperties != nullptr) {
		pProperties[0] = {};
		pProperties[0].queueFlags = VK_QUEUE_TRANSFER_BIT;
		pProperties[1] = {};
		pProperties[1].queueFlags = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT;
	}
	*pCount = 2;
}

inline VKAPI_ATTR VkResult VKAPI_CALL FakeEnumerateDeviceExtensionProperties(VkPhysicalDevice, const char*,
																			 uint32_t* pCount,
																			 VkExtensionProperties* pProperties)
{
	if (pProperties != nullptr) {
		for (std::size_t i = 0; i < gDriver->deviceExtensions.size() && i < *pCount; ++i) {
			pProperties[i] = {};
			std::strncpy(pProperties[i].extensionName, gDriver->deviceExtensions[i].c_str(),
						 VK_MAX_EXTENSION_NAME_SIZE - 1);
		}
	}
	*pCount = (uint32_t)gDriver->deviceExtensions.size();
	return VK_SUCCESS;
}

inline VKAPI_ATTR VkResult VKAPI_CALL FakeGetSurfaceCapabilities(VkPhysicalDevice, VkSurfaceKHR,
																 VkSurfaceCapabilitiesKHR* pCapabilities)
{
	*pCapabilities = {};
	pCapabilities->supportedUsageFlags = gDriver->supportedUsage;
	return VK_SUCCESS;
}

inline VKAPI_ATTR VkResult VKAPI_CALL FakeCreateDevice(VkPhysicalDevice, const VkDeviceCreateInfo* pCreateInfo,
													   const VkAllocationCallbacks*, VkDevice* pDevice)
{
	gDriver->createdExtensions.assign(pCreateInfo->ppEnabledExtensionNames,
									  pCreateInfo->ppEnabledExtensionNames + pCreateInfo->enabledExtensionCount);
	*pDevice = AsHandle<VkDevice>(gDriver->device);
	return VK_SUCCESS;
}

inline VKAPI_ATTR void VKAPI_CALL FakeDestroyDevice(VkDevice device, const VkAllocationCallbacks*)
{
	gDriver->calls.push_back("vkDestroyDevice");
	if (gDriver->poisonDeviceHandleOnDestroy) {
		reinterpret_cast<FakeDispatchable*>(device)->loaderDispatch = nullptr;
	}
}

inline VKAPI_ATTR void VKAPI_CALL FakeGetDeviceQueue(VkDevice device, uint32_t familyIndex, uint32_t, VkQueue* pQueue)
{
	// The loader gives every dispatchable object a device returns the device's dispatch slot; the fake does the same.
	FakeDispatchable& queue = gDriver->queues.at(familyIndex);
	queue.loaderDispatch = reinterpret_cast<FakeDispatchable*>(device)->loaderDispatch;
	*pQueue = AsHandle<VkQueue>(queue);
}

inline VKAPI_ATTR VkResult VKAPI_CALL FakeCreateSwapchain(VkDevice, const VkSwapchainCreateInfoKHR* pCreateInfo,
														  const VkAllocationCallbacks*, VkSwapchainKHR* pSwapchain)
{
	gDriver->createdUsage = pCreateInfo->imageUsage;
	if (gDriver->createResult != VK_SUCCESS) {
		return gDriver->createResult;
	}
	*pSwapchain = gDriver->swapchain;
	return VK_SUCCESS;
}

inline VKAPI_ATTR void VKAPI_CALL FakeDestroySwapchain(VkDevice, VkSwapchainKHR, const VkAllocationCallbacks*)
{
	gDriver->calls.push_back("vkDestroySwapchainKHR");
}

inline VKAPI_ATTR VkResult VKAPI_CALL FakeGetSwapchainImages(VkDevice, VkSwapchainKHR, uint32_t* pCount,
															 VkImage* pImages)
{
	if (pImages != nullptr) {
		std::copy(gDriver->images.begin(), gDriver->images.end(), pImages);
	}
	*pCount = (uint32_t)gDriver->images.size();
	return VK_SUCCESS;
}

inline VKAPI_ATTR VkResult VKAPI_CALL FakeQueuePresent(VkQueue queue, const VkPresentInfoKHR* pInfo)
{
	gDriver->presentQueue = queue;
	gDriver->presentWaits.assign(pInfo->pWaitSemaphores, pInfo->pWaitSemaphores + pInfo->waitSemaphoreCount);
	gDriver->presentChain.clear();
	gDriver->presentIds.clear();
	for (const auto* pEntry = static_cast<const VkBaseInStructure*>(pInfo->pNext); pEntry != nullptr;
		 pEntry = pEntry->pNext) {
		gDriver->presentChain.push_back(pEntry->sType);
		if (pEntry->sType == VK_STRUCTURE_TYPE_PRESENT_ID_KHR) {
			const auto* pPresentId = reinterpret_cast<const VkPresentIdKHR*>(pEntry);
			if (pPresentId->pPresentIds != nullptr) {
				gDriver->presentIds.assign(pPresentId->pPresentIds,
										   pPresentId->pPresentIds + pPresentId->swapchainCount);
			}
		}
	}
	return VK_SUBOPTIMAL_KHR;
}

inline VKAPI_ATTR VkResult VKAPI_CALL FakeSetDeviceLoaderData(VkDevice device, void* object)
{
	static_cast<FakeDispatchable*>(object)->loaderDispatch =
		reinterpret_cast<FakeDispatchable*>(device)->loaderDispatch;
	return VK_SUCCESS;
}

inline VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL FakeGetDeviceProcAddr(VkDevice, const char* name)
{
	if (const auto extra = gDriver->extraDeviceCommands.find(name); extra != gDriver->extraDeviceCommands.end()) {
		return extra->second;
	}
	if (name == "vkDestroyDevice"s) {
		return reinterpret_cast<PFN_vkVoidFunction>(FakeDestroyDevice);
	}
	if (name == "vkGetDeviceQueue"s) {
		return reinterpret_cast<PFN_vkVoidFunction>(FakeGetDeviceQueue);
	}
	if (name == "vkCreateSwapchainKHR"s) {
		return reinterpret_cast<PFN_vkVoidFunction>(FakeCreateSwapchain);
	}
	if (name == "vkDestroySwapchainKHR"s) {
		return reinterpret_cast<PFN_vkVoidFunction>(FakeDestroySwapchain);
	}
	if (name == "vkGetSwapchainImagesKHR"s) {
		return reinterpret_cast<PFN_vkVoidFunction>(FakeGetSwapchainImages);
	}
	if (name == "vkQueuePresentKHR"s && gDriver->deviceExposesPresent) {
		return reinterpret_cast<PFN_vkVoidFunction>(FakeQueuePresent);
	}
	return nullptr;
}

inline VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL FakeGetInstanceProcAddr(VkInstance, const char* name)
{
	if (name == "vkGetDeviceProcAddr"s) {
		return reinterpret_cast<PFN_vkVoidFunction>(FakeGetDeviceProcAddr);
	}
	if (name == "vkEnumeratePhysicalDeviceGroups"s) {
		return reinterpret_cast<PFN_vkVoidFunction>(FakeEnumeratePhysicalDeviceGroups);
	}
	if (gDriver->instanceExposesDeviceCommands) {
		// Instance level: some physical device supports swapchains, whether or not a given device enabled it.
		if (name == "vkQueuePresentKHR"s) {
			return reinterpret_cast<PFN_vkVoidFunction>(FakeQueuePresent);
		}
		if (const PFN_vkVoidFunction device = FakeGetDeviceProcAddr(VK_NULL_HANDLE, name); device != nullptr) {
			return device;
		}
	}
	if (name == "vkCreateInstance"s) {
		return reinterpret_cast<PFN_vkVoidFunction>(FakeCreateInstance);
	}
	if (name == "vkDestroyInstance"s) {
		return reinterpret_cast<PFN_vkVoidFunction>(FakeDestroyInstance);
	}
	if (name == "vkEnumeratePhysicalDevices"s) {
		return reinterpret_cast<PFN_vkVoidFunction>(FakeEnumeratePhysicalDevices);
	}
	if (name == "vkGetPhysicalDeviceProperties"s) {
		return reinterpret_cast<PFN_vkVoidFunction>(FakeGetPhysicalDeviceProperties);
	}
	if (name == "vkGetPhysicalDeviceQueueFamilyProperties"s) {
		return reinterpret_cast<PFN_vkVoidFunction>(FakeGetQueueFamilyProperties);
	}
	if (name == "vkEnumerateDeviceExtensionProperties"s) {
		return reinterpret_cast<PFN_vkVoidFunction>(FakeEnumerateDeviceExtensionProperties);
	}
	if (name == "vkGetPhysicalDeviceSurfaceCapabilitiesKHR"s) {
		return reinterpret_cast<PFN_vkVoidFunction>(FakeGetSurfaceCapabilities);
	}
	if (name == "vkCreateDevice"s) {
		return reinterpret_cast<PFN_vkVoidFunction>(FakeCreateDevice);
	}
	return nullptr;
}

/// Adapter that records every hook it receives into a shared journal and applies configurable edits. Its generic
/// observers (swapchain creation and present) are bound to the spy itself, so the subscribe functions take it too.
class SpyAdapter : public vlay::IVulkanAdapter
{
public:
	using SubscribeFn = void (*)(vlay::HookSet&, SpyAdapter&);

	/// Subscribes the swapchain-creation observer (After vkCreateSwapchainKHR) to `spy`.
	static void SubscribeCreate(vlay::HookSet& hooks, SpyAdapter& spy)
	{
		using D = VkuDeviceDispatchTable;
		hooks.After<&D::CreateSwapchainKHR>([&spy](const vlay::ObserveContext& ctx, const VkResult result, auto&&...) {
			spy.ObservedSwapchainCreated(ctx, result);
		});
	}
	/// Subscribes the present observer (After vkQueuePresentKHR) to `spy`.
	static void SubscribePresent(vlay::HookSet& hooks, SpyAdapter& spy)
	{
		using D = VkuDeviceDispatchTable;
		hooks.After<&D::QueuePresentKHR>([&spy](const vlay::ObserveContext& ctx, const VkResult result, auto&&...) {
			spy.ObservedPresent(ctx, result);
		});
	}
	/// Subscribes every hook: the bespoke ones and both generic observers.
	static void SubscribeAll(vlay::HookSet& hooks, SpyAdapter& spy)
	{
		hooks.Subscribe<&F::MutateDeviceCreateInfo>();
		hooks.Subscribe<&F::LifecycleDeviceCreated>();
		hooks.Subscribe<&F::LifecycleDeviceDestroying>();
		hooks.Subscribe<&F::MutateSwapchainCreateInfo>();
		hooks.Subscribe<&F::LifecycleSwapchainDestroying>();
		hooks.Subscribe<&F::MutatePresentAugment>();
		SubscribeCreate(hooks, spy);
		SubscribePresent(hooks, spy);
	}

	SpyAdapter(std::string name, std::vector<std::string>& journal, const SubscribeFn subscribe = &SubscribeAll)
		: name_(std::move(name))
		, journal_(journal)
		, subscribe_(subscribe)
	{}

	[[nodiscard]] std::string Name() const override { return name_; }
	void Subscribe(vlay::HookSet& hooks) override { subscribe_(hooks, *this); }
	void MutateDeviceCreateInfo(const vlay::PhysicalDeviceContext&, vlay::DeviceCreateEdit& edit) override
	{
		journal_.push_back(name_ + ":edit-device");
		for (const std::string& extension : requestExtensions) {
			extensionResults.push_back(edit.RequireExtension(extension));
		}
	}
	void LifecycleDeviceCreated(const vlay::DeviceContext& device) override
	{
		journal_.push_back(name_ + ":device-created");
		contextIds.push_back(device.id);
		deviceName = device.deviceName;
		familyCount = device.queueFamilies.size();
		hasLoaderData = device.setDeviceLoaderData != nullptr;
		enabledExtensions = device.enabledExtensions;
	}
	void LifecycleDeviceDestroying(const vlay::DeviceContext&) override
	{
		journal_.push_back(name_ + ":device-destroying");
	}
	void MutateSwapchainCreateInfo(const vlay::DeviceContext&, vlay::SwapchainCreateEdit& edit) override
	{
		journal_.push_back(name_ + ":edit-swapchain");
		for (const VkImageUsageFlags usage : addUsage) {
			usageResults.push_back(edit.AddUsage(usage));
		}
	}
	/// After vkCreateSwapchainKHR: a created swapchain (the facet, on success only) is recorded.
	void ObservedSwapchainCreated(const vlay::ObserveContext& ctx, const VkResult result)
	{
		const vlay::SwapchainContext* swapchainFacet = ctx.Swapchain();
		if (result != VK_SUCCESS || swapchainFacet == nullptr) {
			return;
		}
		const vlay::SwapchainContext& swapchain = *swapchainFacet;
		journal_.push_back(name_ + ":swapchain-created");
		surfaceIds.push_back(swapchain.surfaceId);
		swapchainImages = swapchain.images.size();
		swapchainUsage = swapchain.imageUsage;
	}
	void LifecycleSwapchainDestroying(const vlay::DeviceContext&, const vlay::SwapchainContext& swapchain) override
	{
		journal_.push_back(name_ + ":swapchain-destroying");
		destroyedSurfaceIds.push_back(swapchain.surfaceId);
	}
	void MutatePresentAugment(vlay::PresentContext& present) override
	{
		journal_.push_back(name_ + ":before-present");
		seenWaits.assign(present.WaitSemaphores().begin(), present.WaitSemaphores().end());
		queueFamily = present.Queue().familyIndex;
		queueFlags = present.Queue().familyFlags;
		if (replacement != VK_NULL_HANDLE) {
			const std::array<VkSemaphore, 1> replaced{replacement};
			present.ReplaceWaitSemaphores(replaced);
		}
		if (chainPresentId) {
			// Both the structure and its id array are locals of this hook; only context storage outlives it.
			const std::span<uint64_t> ids = present.AllocateChainArray<uint64_t>(present.SwapchainCount());
			for (uint32_t i = 0; i < ids.size(); ++i) {
				ids[i] = presentIdBase + present.TargetAt(i).serial;
			}
			const VkPresentIdKHR presentId{.sType = VK_STRUCTURE_TYPE_PRESENT_ID_KHR,
										   .pNext = nullptr,
										   .swapchainCount = (uint32_t)ids.size(),
										   .pPresentIds = ids.data()};
			chainResults.push_back(present.ChainPresentInfo(presentId));
		}
	}
	/// After vkQueuePresentKHR: the present facet is recorded (null facets are not presents the core routed).
	void ObservedPresent(const vlay::ObserveContext& ctx, const VkResult result)
	{
		const vlay::PresentContext* presentFacet = ctx.Present();
		if (presentFacet == nullptr) {
			return;
		}
		const vlay::PresentContext& present = *presentFacet;
		journal_.push_back(name_ + ":after-present");
		afterResult = result;
		startNs = present.DownstreamStartNs();
		endNs = present.DownstreamEndNs();
		for (uint32_t i = 0; i < present.SwapchainCount(); ++i) {
			targets.push_back(present.TargetAt(i));
		}
		chainRecords = present.ChainRecords();
	}

	std::vector<std::string> requestExtensions;
	std::vector<VkImageUsageFlags> addUsage;
	VkSemaphore replacement = VK_NULL_HANDLE;
	bool chainPresentId = false;
	uint64_t presentIdBase = 1000;

	std::vector<bool> extensionResults;
	std::vector<vlay::ContextId> contextIds;
	std::string deviceName;
	std::size_t familyCount = 0;
	bool hasLoaderData = false;
	std::vector<std::string> enabledExtensions;
	std::vector<bool> usageResults;
	std::vector<vlay::SurfaceId> surfaceIds;
	std::vector<vlay::SurfaceId> destroyedSurfaceIds;
	std::size_t swapchainImages = 0;
	VkImageUsageFlags swapchainUsage = 0;
	std::vector<VkSemaphore> seenWaits;
	uint32_t queueFamily = 0;
	VkQueueFlags queueFlags = 0;
	std::vector<bool> chainResults;
	std::vector<vlay::EditRecord> chainRecords;
	VkResult afterResult = VK_SUCCESS;
	int64_t startNs = 0;
	int64_t endNs = 0;
	std::vector<vlay::PresentTarget> targets;
private:
	std::string name_;
	std::vector<std::string>& journal_;
	SubscribeFn subscribe_;
};

/// Adapter whose present hooks throw, to prove the core isolates failures.
class ThrowingAdapter : public vlay::IVulkanAdapter
{
public:
	[[nodiscard]] std::string Name() const override { return "thrower"; }
	void Subscribe(vlay::HookSet& hooks) override
	{
		using D = VkuDeviceDispatchTable;
		hooks.Subscribe<&F::MutatePresentAugment>();
		hooks.After<&D::QueuePresentKHR>([](const vlay::ObserveContext&, const VkResult, auto&&...) { throw 7; });
	}
	void MutatePresentAugment(vlay::PresentContext&) override { throw std::runtime_error("boom"); }
};

/// Adapter whose Subscribe throws: it must end up with no hooks.
class BrokenSubscribeAdapter : public vlay::IVulkanAdapter
{
public:
	[[nodiscard]] std::string Name() const override { return "broken"; }
	void Subscribe(vlay::HookSet&) override { throw std::runtime_error("no hooks for you"); }
	void MutatePresentAugment(vlay::PresentContext&) override { FAIL("unsubscribed hook called"); }
};

template <typename Fn>
Fn Resolve(PFN_vkVoidFunction fn)
{
	return reinterpret_cast<Fn>(fn);
}

/// Installs `adapters` (registration order) as the process-wide adapter set.
template <typename... T>
void Install(std::unique_ptr<T>... adapters)
{
	std::vector<std::unique_ptr<vlay::IVulkanAdapter>> list;
	(list.push_back(std::move(adapters)), ...);
	vlay::InstallInjectedModuleComposition({.adapters = std::move(list)});
}

/// Drives the layer core through a fake loader chain the way the Vulkan loader would.
class FakeChain
{
public:
	explicit FakeChain(FakeDriver& driver) { gDriver = &driver; }
	~FakeChain()
	{
		vlay::InstallInjectedModuleComposition({});
		gDriver = nullptr;
	}
	FakeChain(const FakeChain&) = delete;
	FakeChain& operator=(const FakeChain&) = delete;

	/// How the application finds its physical device.
	enum class Enumeration
	{
		/// vkEnumeratePhysicalDevices.
		Devices,
		/// vkEnumeratePhysicalDeviceGroups only.
		Groups,
	};

	/// vkCreateInstance plus enumeration (routes the physical device to the instance).
	VkPhysicalDevice CreateInstance(const Enumeration enumeration = Enumeration::Devices)
	{
		VkLayerInstanceLink link{.pNext = nullptr,
								 .pfnNextGetInstanceProcAddr = FakeGetInstanceProcAddr,
								 .pfnNextGetPhysicalDeviceProcAddr = nullptr};
		VkLayerInstanceCreateInfo layerInfo{};
		layerInfo.sType = VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO;
		layerInfo.function = VK_LAYER_LINK_INFO;
		layerInfo.u.pLayerInfo = &link;
		VkInstanceCreateInfo info{};
		info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
		info.pNext = &layerInfo;
		REQUIRE(vlay::CreateInstance(&info, nullptr, &instance) == VK_SUCCESS);

		if (enumeration == Enumeration::Groups) {
			const auto enumerateGroups = Resolve<PFN_vkEnumeratePhysicalDeviceGroups>(
				vlay::GetInstanceProcAddr(instance, "vkEnumeratePhysicalDeviceGroups"));
			REQUIRE(enumerateGroups != nullptr);
			uint32_t groupCount = 1;
			VkPhysicalDeviceGroupProperties group{};
			group.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_GROUP_PROPERTIES;
			REQUIRE(enumerateGroups(instance, &groupCount, &group) == VK_SUCCESS);
			REQUIRE(group.physicalDeviceCount == 1);
			return group.physicalDevices[0];
		}
		const auto enumerate =
			Resolve<PFN_vkEnumeratePhysicalDevices>(vlay::GetInstanceProcAddr(instance, "vkEnumeratePhysicalDevices"));
		REQUIRE(enumerate != nullptr);
		uint32_t count = 1;
		VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
		REQUIRE(enumerate(instance, &count, &physicalDevice) == VK_SUCCESS);
		return physicalDevice;
	}

	/// vkCreateDevice with the application enabling `extensions`.
	VkDevice CreateDevice(const VkPhysicalDevice physicalDevice, const std::vector<const char*>& extensions = {})
	{
		VkLayerDeviceLink link{.pNext = nullptr,
							   .pfnNextGetInstanceProcAddr = FakeGetInstanceProcAddr,
							   .pfnNextGetDeviceProcAddr = FakeGetDeviceProcAddr};
		VkLayerDeviceCreateInfo loaderData{};
		loaderData.sType = VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO;
		loaderData.function = VK_LOADER_DATA_CALLBACK;
		loaderData.u.pfnSetDeviceLoaderData = FakeSetDeviceLoaderData;
		VkLayerDeviceCreateInfo layerInfo{};
		layerInfo.sType = VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO;
		layerInfo.pNext = &loaderData;
		layerInfo.function = VK_LAYER_LINK_INFO;
		layerInfo.u.pLayerInfo = &link;
		VkDeviceCreateInfo info{};
		info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
		info.pNext = &layerInfo;
		info.enabledExtensionCount = (uint32_t)extensions.size();
		info.ppEnabledExtensionNames = extensions.data();
		VkDevice device = VK_NULL_HANDLE;
		REQUIRE(vlay::CreateDevice(physicalDevice, &info, nullptr, &device) == VK_SUCCESS);
		return device;
	}

	/// Queue of `family` through the layer's vkGetDeviceQueue.
	static VkQueue GetQueue(const VkDevice device, const uint32_t family)
	{
		const auto getQueue = Resolve<PFN_vkGetDeviceQueue>(vlay::GetDeviceProcAddr(device, "vkGetDeviceQueue"));
		REQUIRE(getQueue != nullptr);
		VkQueue queue = VK_NULL_HANDLE;
		getQueue(device, family, 0, &queue);
		return queue;
	}

	/// Swapchain created through the layer with the application asking for `usage`.
	static VkSwapchainKHR CreateSwapchain(const VkDevice device, const VkImageUsageFlags usage)
	{
		const auto create = Resolve<PFN_vkCreateSwapchainKHR>(vlay::GetDeviceProcAddr(device, "vkCreateSwapchainKHR"));
		REQUIRE(create != nullptr);
		VkSwapchainCreateInfoKHR info{};
		info.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
		info.imageUsage = usage;
		info.imageExtent = {.width = 640, .height = 480};
		VkSwapchainKHR swapchain = VK_NULL_HANDLE;
		REQUIRE(create(device, &info, nullptr, &swapchain) == VK_SUCCESS);
		CHECK(info.imageUsage == usage);
		return swapchain;
	}

	/// Destroys `swapchain` through the layer.
	static void DestroySwapchain(const VkDevice device, const VkSwapchainKHR swapchain)
	{
		Resolve<PFN_vkDestroySwapchainKHR>(vlay::GetDeviceProcAddr(device, "vkDestroySwapchainKHR"))(device, swapchain,
																									 nullptr);
	}

	/// Presents image 2 of `swapchain` on `queue` waiting on `waits`, with `pNext` as the app chain.
	static VkResult Present(const VkDevice device, const VkQueue queue, const VkSwapchainKHR swapchain,
							const std::vector<VkSemaphore>& waits = {}, const void* pNext = nullptr)
	{
		const auto present = Resolve<PFN_vkQueuePresentKHR>(vlay::GetDeviceProcAddr(device, "vkQueuePresentKHR"));
		REQUIRE(present != nullptr);
		const uint32_t imageIndex = 2;
		VkPresentInfoKHR info{};
		info.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
		info.pNext = pNext;
		info.waitSemaphoreCount = (uint32_t)waits.size();
		info.pWaitSemaphores = waits.data();
		info.swapchainCount = 1;
		info.pSwapchains = &swapchain;
		info.pImageIndices = &imageIndex;
		const VkResult result = present(queue, &info);
		CHECK(info.pWaitSemaphores == waits.data());
		return result;
	}

	/// Destroys `device` through the layer.
	static void DestroyDevice(const VkDevice device)
	{
		Resolve<PFN_vkDestroyDevice>(vlay::GetDeviceProcAddr(device, "vkDestroyDevice"))(device, nullptr);
	}

	/// Destroys the instance through the layer.
	void DestroyInstance()
	{
		Resolve<PFN_vkDestroyInstance>(vlay::GetInstanceProcAddr(instance, "vkDestroyInstance"))(instance, nullptr);
	}

	VkInstance instance = VK_NULL_HANDLE;
};

/// Counts and results of the fake command-buffer and queue commands. Tests route these through the layer, so the
/// counters show what reached the driver, how often, and with which arguments.
struct DownstreamCalls
{
	/// vkAllocateCommandBuffers calls.
	std::atomic<int> allocate{0};
	/// vkFreeCommandBuffers calls.
	std::atomic<int> freeBuffers{0};
	/// vkBeginCommandBuffer calls.
	std::atomic<int> begin{0};
	/// vkCmdDraw calls.
	std::atomic<int> draw{0};
	/// vkQueueSubmit calls.
	std::atomic<int> submit{0};
	/// vertexCount of the last vkCmdDraw the driver saw.
	std::atomic<uint32_t> lastDrawVertices{0};
	/// submitCount of the last vkQueueSubmit the driver saw.
	std::atomic<uint32_t> lastSubmitCount{0};
	/// Result vkBeginCommandBuffer returns.
	std::atomic<VkResult> beginResult{VK_SUCCESS};
	/// Result vkQueueSubmit returns.
	std::atomic<VkResult> submitResult{VK_SUCCESS};
	/// vkCmdWriteTimestamp calls the driver saw.
	std::atomic<int> timestamp{0};
	/// vkCmdInsertDebugUtilsLabelEXT calls the driver saw.
	std::atomic<int> insertLabel{0};
	/// Command buffer of the last vkCmdWriteTimestamp the driver saw.
	std::atomic<VkCommandBuffer> lastTimestampBuffer{VK_NULL_HANDLE};
	/// Command buffer of the last vkCmdInsertDebugUtilsLabelEXT the driver saw.
	std::atomic<VkCommandBuffer> lastLabelBuffer{VK_NULL_HANDLE};
};

/// Downstream counters shared with the C-style fake commands below.
inline DownstreamCalls gDown;

/// Zeroes the downstream counters and results before a test.
inline void ResetDownstream()
{
	gDown.allocate = 0;
	gDown.freeBuffers = 0;
	gDown.begin = 0;
	gDown.draw = 0;
	gDown.submit = 0;
	gDown.lastDrawVertices = 0;
	gDown.lastSubmitCount = 0;
	gDown.beginResult = VK_SUCCESS;
	gDown.submitResult = VK_SUCCESS;
	gDown.timestamp = 0;
	gDown.insertLabel = 0;
	gDown.lastTimestampBuffer = VK_NULL_HANDLE;
	gDown.lastLabelBuffer = VK_NULL_HANDLE;
}

/// Command buffers the fake driver allocated. Each one's loader dispatch slot is the device's, as the loader arranges.
inline std::deque<FakeDispatchable> gBuffers;

/// Fake vkAllocateCommandBuffers: counts the call and hands out buffers that carry the device's dispatch slot.
inline VKAPI_ATTR VkResult VKAPI_CALL FakeAllocateBuffers(VkDevice device, const VkCommandBufferAllocateInfo* pInfo,
														  VkCommandBuffer* pBuffers)
{
	++gDown.allocate;
	for (uint32_t i = 0; i < pInfo->commandBufferCount; ++i) {
		gBuffers.emplace_back();
		gBuffers.back().loaderDispatch = reinterpret_cast<FakeDispatchable*>(device)->loaderDispatch;
		pBuffers[i] = AsHandle<VkCommandBuffer>(gBuffers.back());
	}
	return VK_SUCCESS;
}

/// Fake vkFreeCommandBuffers: counts the call.
inline VKAPI_ATTR void VKAPI_CALL FakeFreeBuffers(VkDevice, VkCommandPool, uint32_t, const VkCommandBuffer*)
{
	++gDown.freeBuffers;
}

/// Fake vkBeginCommandBuffer: counts the call and returns the configured result.
inline VKAPI_ATTR VkResult VKAPI_CALL FakeBeginBuffer(VkCommandBuffer, const VkCommandBufferBeginInfo*)
{
	++gDown.begin;
	return gDown.beginResult;
}

/// Fake vkCmdDraw: counts the call and records its vertex count.
inline VKAPI_ATTR void VKAPI_CALL FakeDraw(VkCommandBuffer, uint32_t vertexCount, uint32_t, uint32_t, uint32_t)
{
	++gDown.draw;
	gDown.lastDrawVertices = vertexCount;
}

/// Fake vkQueueSubmit: counts the call, records its submit count, and returns the configured result.
inline VKAPI_ATTR VkResult VKAPI_CALL FakeSubmit(VkQueue, uint32_t submitCount, const VkSubmitInfo*, VkFence)
{
	++gDown.submit;
	gDown.lastSubmitCount = submitCount;
	return gDown.submitResult;
}

/// Fake vkCmdWriteTimestamp: counts the call and records its command buffer.
inline VKAPI_ATTR void VKAPI_CALL FakeWriteTimestamp(VkCommandBuffer buffer, VkPipelineStageFlagBits, VkQueryPool,
													 uint32_t)
{
	++gDown.timestamp;
	gDown.lastTimestampBuffer = buffer;
}

/// Fake vkCmdInsertDebugUtilsLabelEXT: counts the call and records its command buffer.
inline VKAPI_ATTR void VKAPI_CALL FakeInsertLabel(VkCommandBuffer buffer, const VkDebugUtilsLabelEXT*)
{
	++gDown.insertLabel;
	gDown.lastLabelBuffer = buffer;
}

/// Makes the fake driver expose the observed commands at device level, and the timestamp and label commands the
/// instrument handlers insert.
inline void ExposeObserveCommands(FakeDriver& driver)
{
	driver.extraDeviceCommands["vkAllocateCommandBuffers"] = reinterpret_cast<PFN_vkVoidFunction>(FakeAllocateBuffers);
	driver.extraDeviceCommands["vkFreeCommandBuffers"] = reinterpret_cast<PFN_vkVoidFunction>(FakeFreeBuffers);
	driver.extraDeviceCommands["vkBeginCommandBuffer"] = reinterpret_cast<PFN_vkVoidFunction>(FakeBeginBuffer);
	driver.extraDeviceCommands["vkCmdDraw"] = reinterpret_cast<PFN_vkVoidFunction>(FakeDraw);
	driver.extraDeviceCommands["vkQueueSubmit"] = reinterpret_cast<PFN_vkVoidFunction>(FakeSubmit);
	driver.extraDeviceCommands["vkCmdWriteTimestamp"] = reinterpret_cast<PFN_vkVoidFunction>(FakeWriteTimestamp);
	driver.extraDeviceCommands["vkCmdInsertDebugUtilsLabelEXT"] = reinterpret_cast<PFN_vkVoidFunction>(FakeInsertLabel);
}
} // namespace vlaytest
