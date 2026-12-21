// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <VulkanOverlayAdapter.h>

#include <InjectedFramework/FrameworkConfig.h>
#include <InjectedFramework/Framework.h>

#include <VulkanLayerCore/EditBuilders.h>
#include <VulkanLayerCore/HookSet.h>
#include <VulkanLayerCore/IVulkanAdapter.h>
#include <VulkanLayerCore/LayerEntrypoints.h>
#include <VulkanLayerCore/LayerLookup.h>
#include <VulkanLayerCore/AdapterRegistry.h>
#include <VulkanLayerCore/PresentContext.h>

#include <catch2/catch_test_macros.hpp>

#include <vulkan/vulkan_core.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "VulkanFakeChain.h"

using namespace vlaytest;
using namespace std::string_literals;

TEST_CASE("layer core fans subscribed hooks out to adapters in order", "[unit][ci][vlay]")
{
	FakeDriver driver;
	FakeChain chain(driver);
	std::vector<std::string> journal;
	const auto semA = reinterpret_cast<VkSemaphore>(0xA0);
	const auto semB = reinterpret_cast<VkSemaphore>(0xB0);
	auto first = std::make_unique<SpyAdapter>("a", journal);
	auto second = std::make_unique<SpyAdapter>("b", journal);
	SpyAdapter& spyA = *first;
	SpyAdapter& spyB = *second;
	spyA.replacement = semA;
	spyB.replacement = semB;
	spyA.requestExtensions = {"VK_EXT_fake_supported"};
	spyB.requestExtensions = {"VK_EXT_fake_supported", "VK_EXT_not_exposed", "VK_KHR_swapchain"};
	spyA.addUsage = {VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT};
	spyB.addUsage = {VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, VK_IMAGE_USAGE_STORAGE_BIT};
	Install(std::move(first), std::move(second));

	const VkPhysicalDevice physicalDevice = chain.CreateInstance();
	const VkDevice device = chain.CreateDevice(physicalDevice, {"VK_KHR_swapchain"});
	CHECK(spyA.deviceName == "Fake GPU");
	CHECK(spyA.familyCount == 2);
	CHECK(spyA.hasLoaderData);
	// Duplicates are already-requested (true), unexposed extensions are refused (false) and never reach the driver.
	CHECK(spyA.extensionResults == std::vector<bool>{true});
	CHECK(spyB.extensionResults == std::vector<bool>{true, false, true});
	CHECK(driver.createdExtensions == std::vector<std::string>{"VK_KHR_swapchain", "VK_EXT_fake_supported"});
	CHECK(spyB.enabledExtensions == driver.createdExtensions);

	// Device-level entry points are intercepted only when the downstream device exposes them.
	CHECK(vlay::GetDeviceProcAddr(device, "vkGetDeviceQueue2") == nullptr);
	CHECK(vlay::GetDeviceProcAddr(device, "vkCmdDraw") == nullptr);
	CHECK(vlay::GetDeviceProcAddr(device, "vkGetDeviceQueue") !=
		  reinterpret_cast<PFN_vkVoidFunction>(FakeGetDeviceQueue));
	// No device: never a detour (it would run without a device context), even for an enabled intercept.
	CHECK(vlay::GetDeviceProcAddr(VK_NULL_HANDLE, "vkGetDeviceQueue") == nullptr);
	CHECK(vlay::GetDeviceProcAddr(VK_NULL_HANDLE, "vkQueuePresentKHR") == nullptr);
	const VkQueue transferQueue = FakeChain::GetQueue(device, 0);
	const VkQueue graphicsQueue = FakeChain::GetQueue(device, 1);
	REQUIRE(transferQueue != graphicsQueue);

	const VkSwapchainKHR swapchain = FakeChain::CreateSwapchain(device, VK_IMAGE_USAGE_TRANSFER_DST_BIT);
	CHECK(spyA.usageResults == std::vector<bool>{true});
	CHECK(spyB.usageResults == std::vector<bool>{true, false});
	CHECK(driver.createdUsage == (VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT));
	CHECK(spyB.swapchainImages == 3);
	CHECK(spyB.swapchainUsage == driver.createdUsage);

	// Present on the second queue of the device: queues share a dispatch slot, so lookup must use the handle.
	const std::vector<VkSemaphore> appWaits{reinterpret_cast<VkSemaphore>(0x51), reinterpret_cast<VkSemaphore>(0x52)};
	CHECK(FakeChain::Present(device, graphicsQueue, swapchain, appWaits) == VK_SUBOPTIMAL_KHR);
	CHECK(driver.presentQueue == graphicsQueue);
	CHECK(spyA.seenWaits == appWaits);
	CHECK(spyB.seenWaits == std::vector<VkSemaphore>{semA});
	CHECK(driver.presentWaits == std::vector<VkSemaphore>{semB});
	CHECK(spyA.queueFamily == 1);
	CHECK(spyA.queueFlags == (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT));
	CHECK(spyA.afterResult == VK_SUBOPTIMAL_KHR);
	CHECK(spyA.startNs > 0);
	CHECK(spyA.startNs <= spyA.endNs);

	FakeChain::DestroySwapchain(device, swapchain);
	FakeChain::DestroyDevice(device);
	chain.DestroyInstance();

	CHECK(journal == std::vector<std::string>{
						 "a:edit-device",
						 "b:edit-device",
						 "a:device-created",
						 "b:device-created",
						 "a:edit-swapchain",
						 "b:edit-swapchain",
						 "b:swapchain-created",
						 "a:swapchain-created",
						 "a:before-present",
						 "b:before-present",
						 "b:after-present",
						 "a:after-present",
						 "b:swapchain-destroying",
						 "a:swapchain-destroying",
						 "b:device-destroying",
						 "a:device-destroying",
					 });
	CHECK(driver.calls == std::vector<std::string>{"vkDestroySwapchainKHR", "vkDestroyDevice", "vkDestroyInstance"});
}

TEST_CASE("layer core calls only subscribed hooks and returns downstream for unneeded intercepts", "[unit][ci][vlay]")
{
	FakeDriver driver;
	FakeChain chain(driver);
	std::vector<std::string> journal;

	SECTION("no adapter needs swapchains or presents")
	{
		Install(std::make_unique<SpyAdapter>("device-only", journal, [](vlay::HookSet& hooks, SpyAdapter&) {
			hooks.Subscribe<&F::LifecycleDeviceCreated>();
		}));
		const VkDevice device = chain.CreateDevice(chain.CreateInstance());
		CHECK(vlay::GetDeviceProcAddr(device, "vkQueuePresentKHR") ==
			  reinterpret_cast<PFN_vkVoidFunction>(FakeQueuePresent));
		CHECK(vlay::GetDeviceProcAddr(device, "vkCreateSwapchainKHR") ==
			  reinterpret_cast<PFN_vkVoidFunction>(FakeCreateSwapchain));
		CHECK(vlay::GetDeviceProcAddr(device, "vkGetDeviceQueue") ==
			  reinterpret_cast<PFN_vkVoidFunction>(FakeGetDeviceQueue));
		// Core-required intercepts stay in place for routing and identity.
		CHECK(vlay::GetDeviceProcAddr(device, "vkDestroyDevice") !=
			  reinterpret_cast<PFN_vkVoidFunction>(FakeDestroyDevice));
		CHECK(vlay::GetInstanceProcAddr(VK_NULL_HANDLE, "vkCreateInstance") != nullptr);
		FakeChain::DestroyDevice(device);
		chain.DestroyInstance();
		CHECK(journal == std::vector<std::string>{"device-only:device-created"});
	}

	SECTION("a present observer pulls in queue, swapchain, and present intercepts but no other hooks")
	{
		auto adapter = std::make_unique<SpyAdapter>("after-only", journal, &SpyAdapter::SubscribePresent);
		SpyAdapter& spy = *adapter;
		Install(std::move(adapter));
		const VkDevice device = chain.CreateDevice(chain.CreateInstance());
		CHECK(vlay::GetDeviceProcAddr(device, "vkQueuePresentKHR") !=
			  reinterpret_cast<PFN_vkVoidFunction>(FakeQueuePresent));
		const VkQueue queue = FakeChain::GetQueue(device, 1);
		const VkSwapchainKHR swapchain = FakeChain::CreateSwapchain(device, VK_IMAGE_USAGE_TRANSFER_DST_BIT);
		CHECK(driver.createdUsage == VK_IMAGE_USAGE_TRANSFER_DST_BIT);
		CHECK(FakeChain::Present(device, queue, swapchain) == VK_SUBOPTIMAL_KHR);
		FakeChain::DestroySwapchain(device, swapchain);
		FakeChain::DestroyDevice(device);
		chain.DestroyInstance();
		CHECK(journal == std::vector<std::string>{"after-only:after-present"});
		REQUIRE(spy.targets.size() == 1);
		CHECK(spy.targets[0].surfaceId != 0);
		CHECK(spy.targets[0].serial == 1);
	}
}

TEST_CASE("layer core identities are monotonic and never reused", "[unit][ci][vlay]")
{
	FakeDriver driver;
	FakeChain chain(driver);
	std::vector<std::string> journal;
	auto adapter = std::make_unique<SpyAdapter>("ids", journal);
	SpyAdapter& spy = *adapter;
	Install(std::move(adapter));

	const VkPhysicalDevice physicalDevice = chain.CreateInstance();
	VkDevice device = chain.CreateDevice(physicalDevice);
	VkQueue queue = FakeChain::GetQueue(device, 1);

	// Swapchain recreation: the driver hands back the same handle value, the core must not.
	const VkSwapchainKHR first = FakeChain::CreateSwapchain(device, VK_IMAGE_USAGE_TRANSFER_DST_BIT);
	FakeChain::Present(device, queue, first);
	FakeChain::Present(device, queue, first);
	FakeChain::DestroySwapchain(device, first);
	const VkSwapchainKHR second = FakeChain::CreateSwapchain(device, VK_IMAGE_USAGE_TRANSFER_DST_BIT);
	REQUIRE(first == second);
	FakeChain::Present(device, queue, second);

	REQUIRE(spy.surfaceIds.size() == 2);
	CHECK(spy.surfaceIds[0] != 0);
	CHECK(spy.surfaceIds[1] > spy.surfaceIds[0]);
	CHECK(spy.destroyedSurfaceIds == std::vector<vlay::SurfaceId>{spy.surfaceIds[0]});
	REQUIRE(spy.targets.size() == 3);
	CHECK(spy.targets[0].surfaceId == spy.surfaceIds[0]);
	CHECK(spy.targets[0].serial == 1);
	CHECK(spy.targets[1].serial == 2);
	CHECK(spy.targets[2].surfaceId == spy.surfaceIds[1]);
	CHECK(spy.targets[2].serial == 1);

	// A swapchain the core never saw created still gets a fresh identity at its first present.
	const auto untracked = reinterpret_cast<VkSwapchainKHR>(0x3001);
	FakeChain::Present(device, queue, untracked);
	REQUIRE(spy.targets.size() == 4);
	CHECK(spy.targets[3].surfaceId > spy.surfaceIds[1]);
	CHECK(spy.targets[3].serial == 1);
	FakeChain::DestroySwapchain(device, untracked);
	CHECK(spy.destroyedSurfaceIds.size() == 1);

	// Device recreation with the same handle value gets a new context id.
	FakeChain::DestroySwapchain(device, second);
	FakeChain::DestroyDevice(device);
	device = chain.CreateDevice(physicalDevice);
	queue = FakeChain::GetQueue(device, 1);
	REQUIRE(spy.contextIds.size() == 2);
	CHECK(spy.contextIds[0] != 0);
	CHECK(spy.contextIds[1] > spy.contextIds[0]);
	FakeChain::DestroyDevice(device);
	chain.DestroyInstance();
}

TEST_CASE("layer core chains adapter present structures and refuses duplicates", "[unit][ci][vlay]")
{
	FakeDriver driver;
	FakeChain chain(driver);
	std::vector<std::string> journal;
	auto first = std::make_unique<SpyAdapter>("a", journal);
	auto second = std::make_unique<SpyAdapter>("b", journal);
	SpyAdapter& spyA = *first;
	SpyAdapter& spyB = *second;
	spyA.chainPresentId = true;
	spyB.chainPresentId = true;
	Install(std::move(first), std::move(second));

	const VkDevice device = chain.CreateDevice(chain.CreateInstance());
	const VkQueue queue = FakeChain::GetQueue(device, 1);
	const VkSwapchainKHR swapchain = FakeChain::CreateSwapchain(device, VK_IMAGE_USAGE_TRANSFER_DST_BIT);

	// The application's chain stays behind the adapter's structure.
	VkPresentRegionsKHR regions{
		.sType = VK_STRUCTURE_TYPE_PRESENT_REGIONS_KHR, .pNext = nullptr, .swapchainCount = 0, .pRegions = nullptr};
	FakeChain::Present(device, queue, swapchain, {}, &regions);
	CHECK(spyA.chainResults == std::vector<bool>{true});
	CHECK(spyB.chainResults == std::vector<bool>{false});
	CHECK(driver.presentChain ==
		  std::vector<VkStructureType>{VK_STRUCTURE_TYPE_PRESENT_ID_KHR, VK_STRUCTURE_TYPE_PRESENT_REGIONS_KHR});
	// The id array was written from adapter-local code; the driver reads it from context storage afterwards.
	CHECK(driver.presentIds == std::vector<uint64_t>{1001});
	// Applied and refused requests are both recorded, attributed to the requesting adapter.
	REQUIRE(spyA.chainRecords.size() == 2);
	CHECK(spyA.chainRecords[0].requester == "a");
	CHECK(spyA.chainRecords[0].kind == "present_chain");
	CHECK(spyA.chainRecords[0].value == std::to_string((int)VK_STRUCTURE_TYPE_PRESENT_ID_KHR));
	CHECK(spyA.chainRecords[0].status == vlay::EditStatus::Applied);
	CHECK(spyA.chainRecords[1].requester == "b");
	CHECK(spyA.chainRecords[1].status == vlay::EditStatus::Conflict);
	CHECK_FALSE(spyA.chainRecords[1].reason.empty());

	// Same adapters, next frame: ids follow the serial.
	FakeChain::Present(device, queue, swapchain);
	CHECK(driver.presentIds == std::vector<uint64_t>{1002});

	// The application already chains the structure: every adapter request is refused.
	VkPresentIdKHR appPresentId{
		.sType = VK_STRUCTURE_TYPE_PRESENT_ID_KHR, .pNext = nullptr, .swapchainCount = 0, .pPresentIds = nullptr};
	FakeChain::Present(device, queue, swapchain, {}, &appPresentId);
	CHECK(spyA.chainResults == std::vector<bool>{true, true, false});
	CHECK(driver.presentChain == std::vector<VkStructureType>{VK_STRUCTURE_TYPE_PRESENT_ID_KHR});
	CHECK(driver.presentIds.empty());

	FakeChain::DestroySwapchain(device, swapchain);
	FakeChain::DestroyDevice(device);
	chain.DestroyInstance();
}

TEST_CASE("layer adapter registry isolates throwing adapters", "[unit][ci][vlay]")
{
	std::vector<std::string> journal;
	auto spy = std::make_unique<SpyAdapter>("spy", journal);
	SpyAdapter& spyRef = *spy;
	std::vector<std::unique_ptr<vlay::IVulkanAdapter>> adapters;
	adapters.push_back(std::make_unique<ThrowingAdapter>());
	adapters.push_back(nullptr);
	adapters.push_back(std::make_unique<BrokenSubscribeAdapter>());
	adapters.push_back(std::move(spy));
	const vlay::AdapterRegistry registry(std::move(adapters));
	REQUIRE(registry.AdapterCount() == 3);
	// The adapter whose Subscribe threw (index 1 after dropping null) has no hooks.
	const auto& subscriptions = registry.Subscriptions();
	const auto before = std::ranges::find(subscriptions, vlay::HookKeyOf<&F::MutatePresentAugment>(),
										  &vlay::AdapterRegistry::HookSubscribers::key);
	REQUIRE(before != subscriptions.end());
	CHECK(before->adapterIndices == std::vector<std::size_t>{0, 2});

	const auto device = std::make_shared<const vlay::DeviceContext>();
	VkPresentInfoKHR info{};
	info.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
	vlay::PresentContext present(vlay::QueueContext{}, device, info, {});
	registry.Dispatch<&F::MutatePresentAugment>(vlay::FanOutOrder::Registration, present);
	const vlay::ObserveFacets facets{.present = &present};
	vlay::ObserveCommand<&VkuDeviceDispatchTable::QueuePresentKHR>::RunAfter(*device, &facets, VK_SUCCESS, VkQueue{},
																			 &info);
	CHECK(journal == std::vector<std::string>{"spy:before-present", "spy:after-present"});
	CHECK(spyRef.seenWaits.empty());
}

TEST_CASE("hook keys are per member function and name it", "[unit][ci][vlay]")
{
	CHECK(vlay::HookKeyOf<&F::MutatePresentAugment>()->name() == "MutatePresentAugment");
	CHECK(vlay::HookKeyOf<&F::MutateSwapchainCreateInfo>()->name() == "MutateSwapchainCreateInfo");
	CHECK(vlay::HookKeyOf<&F::MutatePresentAugment>() != vlay::HookKeyOf<&F::LifecycleSwapchainDestroying>());

	vlay::HookSet hooks;
	hooks.Subscribe<&F::LifecycleSwapchainDestroying>();
	hooks.Subscribe<&F::LifecycleDeviceCreated>();
	hooks.Subscribe<&F::LifecycleSwapchainDestroying>();
	CHECK(hooks.Keys() == std::vector<vlay::HookKey>{vlay::HookKeyOf<&F::LifecycleSwapchainDestroying>(),
													 vlay::HookKeyOf<&F::LifecycleDeviceCreated>()});
	CHECK(hooks.Contains(vlay::HookKeyOf<&F::LifecycleDeviceCreated>()));
	CHECK_FALSE(hooks.Contains(vlay::HookKeyOf<&F::MutatePresentAugment>()));
}

TEST_CASE("device create builder deduplicates and refuses unexposed extensions", "[unit][ci][vlay]")
{
	const std::array<const char*, 1> appExtensions{"VK_KHR_swapchain"};
	VkDeviceCreateInfo appInfo{};
	appInfo.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
	appInfo.enabledExtensionCount = (uint32_t)appExtensions.size();
	appInfo.ppEnabledExtensionNames = appExtensions.data();

	vlay::DeviceCreateBuilder builder(appInfo, std::vector<std::string>{"VK_KHR_swapchain", "VK_EXT_a", "VK_EXT_b"});
	CHECK(builder.RequireExtension("one", "VK_KHR_swapchain") == vlay::EditStatus::AlreadyRequested);
	CHECK(builder.RequireExtension("one", "VK_EXT_a") == vlay::EditStatus::Applied);
	CHECK(builder.RequireExtension("two", "VK_EXT_a") == vlay::EditStatus::AlreadyRequested);
	CHECK(builder.RequireExtension("two", "VK_EXT_missing") == vlay::EditStatus::Conflict);
	CHECK(builder.IsExtensionEnabled("VK_EXT_a"));
	CHECK_FALSE(builder.IsExtensionEnabled("VK_EXT_missing"));

	const VkDeviceCreateInfo merged = builder.BuildCreateInfo();
	REQUIRE(merged.enabledExtensionCount == 2);
	CHECK(merged.ppEnabledExtensionNames[0] == "VK_KHR_swapchain"s);
	CHECK(merged.ppEnabledExtensionNames[1] == "VK_EXT_a"s);
	CHECK(appInfo.enabledExtensionCount == 1);
	REQUIRE(builder.Records().size() == 4);
	CHECK(builder.Records()[3].requester == "two");
	CHECK(builder.Records()[3].kind == "device_extension");
	CHECK_FALSE(builder.Records()[3].reason.empty());

	// Unknown support (query unavailable): requests are accepted.
	vlay::DeviceCreateBuilder unknown(appInfo, std::nullopt);
	CHECK(unknown.RequireExtension("one", "VK_EXT_anything") == vlay::EditStatus::Applied);
}

TEST_CASE("swapchain create builder adds supported usage only", "[unit][ci][vlay]")
{
	VkSwapchainCreateInfoKHR appInfo{};
	appInfo.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
	appInfo.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
	vlay::SwapchainCreateBuilder builder(appInfo,
										 VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
	const std::string requester = "overlay";
	vlay::SwapchainCreateEdit edit(builder, requester);
	CHECK(edit.AddUsage(VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT));
	CHECK(edit.AddUsage(VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT));
	CHECK_FALSE(edit.AddUsage(VK_IMAGE_USAGE_STORAGE_BIT));
	CHECK(edit.Info().imageUsage == (VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT));
	REQUIRE(builder.Records().size() == 3);
	CHECK(builder.Records()[0].status == vlay::EditStatus::Applied);
	CHECK(builder.Records()[1].status == vlay::EditStatus::AlreadyRequested);
	CHECK(builder.Records()[2].status == vlay::EditStatus::Conflict);
	CHECK(builder.Records()[2].value == "0x8");
}

TEST_CASE("swapchain create builder adds only guaranteed usage when surface capabilities are unknown",
		  "[unit][ci][vlay]")
{
	VkSwapchainCreateInfoKHR appInfo{};
	appInfo.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
	appInfo.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
	vlay::SwapchainCreateBuilder builder(appInfo, std::nullopt);
	const std::string requester = "inspection";
	vlay::SwapchainCreateEdit edit(builder, requester);
	CHECK_FALSE(edit.AddUsage(VK_IMAGE_USAGE_TRANSFER_SRC_BIT));
	CHECK(edit.AddUsage(VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT));
	// Bits the application already requested need no capability check.
	CHECK(edit.AddUsage(VK_IMAGE_USAGE_TRANSFER_DST_BIT));
	CHECK(edit.Info().imageUsage == (VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT));
	REQUIRE(builder.Records().size() == 3);
	CHECK(builder.Records()[0].status == vlay::EditStatus::Conflict);
	CHECK(builder.Records()[0].reason == "surface capabilities unavailable");
	CHECK(builder.Records()[1].status == vlay::EditStatus::Applied);
	CHECK(builder.Records()[2].status == vlay::EditStatus::AlreadyRequested);
}

TEST_CASE("present context hands downstream the effective wait set", "[unit][ci][vlay]")
{
	const std::array<VkSemaphore, 2> appWaits{reinterpret_cast<VkSemaphore>(0x1), reinterpret_cast<VkSemaphore>(0x2)};
	const std::array<VkSwapchainKHR, 2> swapchains{reinterpret_cast<VkSwapchainKHR>(0x10),
												   reinterpret_cast<VkSwapchainKHR>(0x20)};
	const std::array<uint32_t, 2> indices{4, 7};
	const std::array<vlay::PresentTarget, 2> targets{vlay::PresentTarget{.surfaceId = 5, .serial = 9},
													 vlay::PresentTarget{.surfaceId = 6, .serial = 1}};
	VkPresentInfoKHR info{};
	info.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
	info.waitSemaphoreCount = (uint32_t)appWaits.size();
	info.pWaitSemaphores = appWaits.data();
	info.swapchainCount = (uint32_t)swapchains.size();
	info.pSwapchains = swapchains.data();
	info.pImageIndices = indices.data();

	vlay::PresentContext present(vlay::QueueContext{}, std::make_shared<const vlay::DeviceContext>(), info, targets);
	CHECK_FALSE(present.WaitSemaphoresReplaced());
	CHECK(present.SwapchainAt(1) == swapchains[1]);
	CHECK(present.ImageIndexAt(1) == 7);
	CHECK(present.TargetAt(0).serial == 9);
	CHECK(present.TargetAt(1).surfaceId == 6);
	CHECK(present.TargetAt(2).surfaceId == 0);
	VkPresentInfoKHR downstream = present.BuildDownstreamPresentInfo();
	CHECK(downstream.waitSemaphoreCount == 2);
	CHECK(downstream.pWaitSemaphores[1] == appWaits[1]);
	CHECK(downstream.pNext == nullptr);

	present.ReplaceWaitSemaphores({});
	CHECK(present.WaitSemaphoresReplaced());
	downstream = present.BuildDownstreamPresentInfo();
	CHECK(downstream.waitSemaphoreCount == 0);
	CHECK(downstream.pWaitSemaphores == nullptr);
	CHECK(downstream.pSwapchains == swapchains.data());
}

TEST_CASE("present context chain storage is zeroed, bounded, and recorded", "[unit][ci][vlay]")
{
	VkPresentInfoKHR info{};
	info.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
	vlay::PresentContext present(vlay::QueueContext{}, std::make_shared<const vlay::DeviceContext>(), info, {});
	CHECK_FALSE(present.HasChainRequests());
	CHECK(present.ChainSignature() == 0);

	const std::span<uint64_t> ids = present.AllocateChainArray<uint64_t>(4);
	REQUIRE(ids.size() == 4);
	CHECK(std::ranges::all_of(ids, [](const uint64_t id) { return id == 0; }));
	CHECK(present.AllocateChainArray<uint64_t>(0).empty());
	// Larger than the whole per-present storage: refused, recorded, and nothing is chained.
	CHECK(present.AllocateChainArray<uint64_t>(10'000).empty());
	REQUIRE(present.HasChainRequests());
	const std::vector<vlay::EditRecord> records = present.ChainRecords();
	REQUIRE(records.size() == 1);
	CHECK(records[0].kind == "present_chain_storage");
	CHECK(records[0].value == "80000");
	CHECK(records[0].status == vlay::EditStatus::Conflict);
	CHECK(records[0].requester == "unknown");
	CHECK(present.BuildDownstreamPresentInfo().pNext == nullptr);

	// The signature tracks the request pattern.
	const uint64_t before = present.ChainSignature();
	CHECK(before != 0);
	const VkPresentIdKHR presentId{.sType = VK_STRUCTURE_TYPE_PRESENT_ID_KHR,
								   .pNext = nullptr,
								   .swapchainCount = (uint32_t)ids.size(),
								   .pPresentIds = ids.data()};
	CHECK(present.ChainPresentInfo(presentId));
	CHECK(present.ChainSignature() != before);
}

TEST_CASE("vkGetInstanceProcAddr hands out intercepts only where the downstream instance exposes them",
		  "[unit][ci][vlay]")
{
	FakeDriver driver;
	FakeChain chain(driver);
	std::vector<std::string> journal;
	Install(std::make_unique<SpyAdapter>("after-only", journal, &SpyAdapter::SubscribePresent));
	chain.CreateInstance();

	// Subscribed device rows the instance does not expose (no swapchain support, 1.0 instance): null, not a
	// detour that would bail out without writing its outputs.
	CHECK(vlay::GetInstanceProcAddr(chain.instance, "vkQueuePresentKHR") == nullptr);
	CHECK(vlay::GetInstanceProcAddr(chain.instance, "vkGetDeviceQueue2") == nullptr);
	// Core-required instance rows follow the same rule: no VK_KHR_device_group_creation, no KHR alias.
	CHECK(vlay::GetInstanceProcAddr(chain.instance, "vkEnumeratePhysicalDeviceGroupsKHR") == nullptr);
	CHECK(vlay::GetInstanceProcAddr(chain.instance, "vkEnumeratePhysicalDeviceGroups") !=
		  reinterpret_cast<PFN_vkVoidFunction>(FakeEnumeratePhysicalDeviceGroups));
	CHECK(vlay::GetInstanceProcAddr(chain.instance, "vkGetDeviceProcAddr") ==
		  reinterpret_cast<PFN_vkVoidFunction>(vlay::GetDeviceProcAddr));
	// Global rows never ask downstream; the loader's GetInstanceProcAddr(NULL, "vkCreateDevice") idiom resolves.
	CHECK(vlay::GetInstanceProcAddr(chain.instance, "vkGetInstanceProcAddr") ==
		  reinterpret_cast<PFN_vkVoidFunction>(vlay::GetInstanceProcAddr));
	CHECK(vlay::GetInstanceProcAddr(VK_NULL_HANDLE, "vkCreateDevice") ==
		  vlay::GetInstanceProcAddr(chain.instance, "vkCreateDevice"));
	CHECK(vlay::GetInstanceProcAddr(VK_NULL_HANDLE, "vkCreateDevice") !=
		  reinterpret_cast<PFN_vkVoidFunction>(FakeCreateDevice));
	// Unintercepted names forward downstream.
	CHECK(vlay::GetInstanceProcAddr(chain.instance, "vkGetPhysicalDeviceProperties") ==
		  reinterpret_cast<PFN_vkVoidFunction>(FakeGetPhysicalDeviceProperties));

	// Once the instance exposes the device commands, the subscribed rows return detours.
	driver.instanceExposesDeviceCommands = true;
	const PFN_vkVoidFunction present = vlay::GetInstanceProcAddr(chain.instance, "vkQueuePresentKHR");
	CHECK(present != nullptr);
	CHECK(present != reinterpret_cast<PFN_vkVoidFunction>(FakeQueuePresent));

	// A detour reached for a device the core does not know writes a null queue instead of leaving garbage.
	FakeDispatchable strangerDevice{&gDispatchSlots[1]};
	const auto getQueue = Resolve<PFN_vkGetDeviceQueue>(vlay::GetInstanceProcAddr(chain.instance, "vkGetDeviceQueue"));
	REQUIRE(getQueue != nullptr);
	VkQueue queue = reinterpret_cast<VkQueue>(0xdead);
	getQueue(AsHandle<VkDevice>(strangerDevice), 0, 0, &queue);
	CHECK(queue == VK_NULL_HANDLE);
	chain.DestroyInstance();
}

TEST_CASE("layer core present without a downstream present assigns no identities", "[unit][ci][vlay]")
{
	FakeDriver driver;
	driver.instanceExposesDeviceCommands = true;
	driver.deviceExposesPresent = false;
	FakeChain chain(driver);
	std::vector<std::string> journal;
	auto adapter = std::make_unique<SpyAdapter>("ids", journal);
	SpyAdapter& spy = *adapter;
	Install(std::move(adapter));
	const VkDevice device = chain.CreateDevice(chain.CreateInstance());
	const VkQueue queue = FakeChain::GetQueue(device, 1);
	CHECK(vlay::GetDeviceProcAddr(device, "vkQueuePresentKHR") == nullptr);

	const VkSwapchainKHR first = FakeChain::CreateSwapchain(device, VK_IMAGE_USAGE_TRANSFER_DST_BIT);
	// Reachable only through vkGetInstanceProcAddr; the call fails before any swapchain gets an id or serial.
	const auto present = Resolve<PFN_vkQueuePresentKHR>(vlay::GetInstanceProcAddr(chain.instance, "vkQueuePresentKHR"));
	REQUIRE(present != nullptr);
	const auto untracked = reinterpret_cast<VkSwapchainKHR>(0x3001);
	const uint32_t imageIndex = 0;
	VkPresentInfoKHR info{};
	info.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
	info.swapchainCount = 1;
	info.pSwapchains = &untracked;
	info.pImageIndices = &imageIndex;
	CHECK(present(queue, &info) == VK_ERROR_INITIALIZATION_FAILED);
	CHECK(spy.targets.empty());
	FakeChain::DestroySwapchain(device, first);
	const VkSwapchainKHR second = FakeChain::CreateSwapchain(device, VK_IMAGE_USAGE_TRANSFER_DST_BIT);
	REQUIRE(spy.surfaceIds.size() == 2);
	CHECK(spy.surfaceIds[1] == spy.surfaceIds[0] + 1);
	FakeChain::DestroySwapchain(device, second);
	FakeChain::DestroyDevice(device);
	chain.DestroyInstance();
}

TEST_CASE("device-group enumeration routes physical devices to their instance", "[unit][ci][vlay]")
{
	FakeDriver driver;
	FakeChain chain(driver);
	std::vector<std::string> journal;
	auto adapter = std::make_unique<SpyAdapter>("groups", journal);
	SpyAdapter& spy = *adapter;
	Install(std::move(adapter));

	// The application never calls vkEnumeratePhysicalDevices; the device still gets instance-level facts.
	const VkDevice device = chain.CreateDevice(chain.CreateInstance(FakeChain::Enumeration::Groups));
	CHECK(spy.deviceName == "Fake GPU");
	CHECK(spy.familyCount == 2);
	CHECK(FakeChain::GetQueue(device, 1) != VK_NULL_HANDLE);
	FakeChain::DestroyDevice(device);
	chain.DestroyInstance();
}

TEST_CASE("layer core retires leaked swapchains before their device", "[unit][ci][vlay]")
{
	FakeDriver driver;
	FakeChain chain(driver);
	std::vector<std::string> journal;
	auto adapter = std::make_unique<SpyAdapter>("spy", journal);
	SpyAdapter& spy = *adapter;
	Install(std::move(adapter));
	const VkDevice device = chain.CreateDevice(chain.CreateInstance());
	const VkSwapchainKHR swapchain = FakeChain::CreateSwapchain(device, VK_IMAGE_USAGE_TRANSFER_DST_BIT);
	REQUIRE(swapchain != VK_NULL_HANDLE);
	journal.clear();

	// The application destroys the device without destroying its swapchain.
	FakeChain::DestroyDevice(device);
	CHECK(journal == std::vector<std::string>{"spy:swapchain-destroying", "spy:device-destroying"});
	CHECK(spy.destroyedSurfaceIds == spy.surfaceIds);
	// The core never destroys the application's swapchain on its behalf.
	CHECK(driver.calls == std::vector<std::string>{"vkDestroyDevice"});
	chain.DestroyInstance();
}

TEST_CASE("device destroy forgets the device by the key read before the downstream destroy", "[unit][ci][vlay]")
{
	FakeDriver driver;
	driver.poisonDeviceHandleOnDestroy = true;
	FakeChain chain(driver);
	const VkDevice device = chain.CreateDevice(chain.CreateInstance());
	// The loader dispatch key is the handle's first word; read it here, while the handle is still valid.
	void* const key = *reinterpret_cast<void**>(device);
	REQUIRE(key != nullptr);
	REQUIRE(vlay::FindDeviceContext(device) != nullptr);

	FakeChain::DestroyDevice(device);
	// The driver cleared the handle's word during the destroy; the entry must still be released under the saved key.
	std::shared_ptr<const vlay::DeviceContext> keepAlive;
	CHECK(vlay::FindDeviceContextByKey(key, keepAlive) == nullptr);
	CHECK(keepAlive == nullptr);
	chain.DestroyInstance();
}

TEST_CASE("layer adapter registry counts every hook exception", "[unit][ci][vlay]")
{
	std::vector<std::unique_ptr<vlay::IVulkanAdapter>> adapters;
	adapters.push_back(std::make_unique<ThrowingAdapter>());
	adapters.push_back(std::make_unique<BrokenSubscribeAdapter>());
	const vlay::AdapterRegistry registry(std::move(adapters));
	CHECK(registry.ExceptionCount(1, nullptr) == 1);
	CHECK(registry.ExceptionCount(0, nullptr) == 0);

	const auto device = std::make_shared<const vlay::DeviceContext>();
	VkPresentInfoKHR info{};
	info.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
	vlay::PresentContext present(vlay::QueueContext{}, device, info, {});
	for (int i = 0; i < 5; ++i) {
		registry.Dispatch<&F::MutatePresentAugment>(vlay::FanOutOrder::Registration, present);
	}
	const vlay::ObserveFacets facets{.present = &present};
	vlay::ObserveCommand<&VkuDeviceDispatchTable::QueuePresentKHR>::RunAfter(*device, &facets, VK_SUCCESS, VkQueue{},
																			 &info);
	// The adapter stays subscribed: every throw is counted (logging is limited to powers of two).
	CHECK(registry.ExceptionCount(0, vlay::HookKeyOf<&F::MutatePresentAugment>()) == 5);
	CHECK(registry.ExceptionCount(
			  0, vlay::ObserveKeyOf<&VkuDeviceDispatchTable::QueuePresentKHR, vlay::ObserveTiming::After>()) == 1);
}

TEST_CASE("overlay adapter declines devices without a parent instance", "[unit][ci][vlay][overlay]")
{
	VkSwapchainCreateInfoKHR appInfo{};
	appInfo.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
	appInfo.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;

	pmon::lin::ifr::Framework runtime(pmon::lin::ifr::FrameworkConfig{.api = pmon::lin::ipc::GraphicsApi::Vulkan});
	pmon::lin::ovl::vk::VulkanOverlayAdapter overlay(runtime.Services());
	vlay::DeviceContext orphan;
	orphan.device = reinterpret_cast<VkDevice>(0x10);
	overlay.LifecycleDeviceCreated(orphan);
	vlay::SwapchainCreateBuilder orphanBuilder(appInfo, std::nullopt);
	const std::string name = overlay.Name();
	vlay::SwapchainCreateEdit orphanEdit(orphanBuilder, name);
	overlay.MutateSwapchainCreateInfo(orphan, orphanEdit);
	CHECK(orphanBuilder.Records().empty());
	CHECK(orphanBuilder.Info().imageUsage == VK_IMAGE_USAGE_TRANSFER_DST_BIT);

	vlay::DeviceContext routed;
	routed.device = reinterpret_cast<VkDevice>(0x20);
	routed.instance = std::make_shared<const vlay::InstanceContext>();
	overlay.LifecycleDeviceCreated(routed);
	vlay::SwapchainCreateBuilder routedBuilder(appInfo, std::nullopt);
	vlay::SwapchainCreateEdit routedEdit(routedBuilder, name);
	overlay.MutateSwapchainCreateInfo(routed, routedEdit);
	REQUIRE(routedBuilder.Records().size() == 1);
	CHECK(routedBuilder.Info().imageUsage == (VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT));
	overlay.LifecycleDeviceDestroying(routed);
}
