// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <VulkanPresentAdapter.h>

#include <Measurement/Present/FrameChannelHandler.h>

#include <VulkanLayerCore/AdapterRegistry.h>
#include <VulkanLayerCore/LayerContexts.h>
#include <VulkanLayerCore/Observe.h>
#include <VulkanLayerCore/ObserveFacets.h>
#include <VulkanLayerCore/PresentContext.h>

#include <InjectedFramework/FrameworkConfig.h>
#include <InjectedFramework/FrameworkEnvironment.h>
#include <InjectedFramework/Framework.h>

#include <Ipc/RecorderReactor.h>

#include "unit_test_helpers.h"
#include <Ipc/Wire.h>

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <type_traits>
#include <vector>

namespace ifr = pmon::lin::ifr;
namespace ipc = pmon::lin::ipc;
namespace present = pmon::lin::msr::present;
namespace vlay = pmon::lin::vlay;
using namespace std::string_literals;

namespace {
/// True for field types an observation may carry: plain arithmetic values, enums, and bounded inline text.
template <class T>
constexpr bool kPlainField_ = std::is_arithmetic_v<T> || std::is_enum_v<T> || std::is_same_v<T, ipc::BoundedString<64>>;

/// Lookup over a fixed environment map.
ifr::EnvLookup EnvFrom_(const std::map<std::string, std::string>& env)
{
	return [env](const char* name) -> const char* {
		const auto it = env.find(name);
		return it != env.end() ? it->second.c_str() : nullptr;
	};
}

using unit_test::WaitFor;
} // namespace

TEST_CASE("injected framework module lists are trimmed, lowercased, and deduplicated", "[unit][ci][framework]")
{
	CHECK(ifr::ParseModuleList("present, Overlay ,,present,inspection") ==
		  std::vector<std::string>{"present", "overlay", "inspection"});
	CHECK(ifr::ParseModuleList("").empty());
	CHECK(ifr::ParseModuleList(" , ").empty());
}

TEST_CASE("injected framework config reads modules and IPC settings from the environment", "[unit][ci][framework]")
{
	SECTION("unset PMON_MODULES composes the default set")
	{
		const ifr::FrameworkConfig config = ifr::ReadFrameworkConfig(ipc::GraphicsApi::Vulkan, EnvFrom_({}));
		CHECK(config.modules == std::vector<std::string>{ifr::kPresentModule});
		CHECK_FALSE(config.modulesFromEnvironment);
		CHECK(config.ipc.socketSpec.empty());
		CHECK(config.ipc.api == ipc::GraphicsApi::Vulkan);
	}
	SECTION("an explicit list replaces the default, even when empty")
	{
		const ifr::FrameworkConfig config =
			ifr::ReadFrameworkConfig(ipc::GraphicsApi::Vulkan, EnvFrom_({{ifr::kFrameworkModulesEnv, ""}}));
		CHECK(config.modules.empty());
		CHECK(config.modulesFromEnvironment);
		CHECK_FALSE(config.Requests(ifr::kPresentModule));
	}
	SECTION("IPC socket setting")
	{
		const ifr::FrameworkConfig config =
			ifr::ReadFrameworkConfig(ipc::GraphicsApi::Vulkan, EnvFrom_({
																   {ifr::kFrameworkModulesEnv, "overlay"},
																   {ipc::kIpcSocketEnv, "@pmon/1/x"},
															   }));
		CHECK(config.Requests(ifr::kOverlayModule));
		CHECK(config.ipc.socketSpec == "@pmon/1/x");
	}
}

TEST_CASE("Present payloads hold no retainable native objects", "[unit][ci][framework]")
{
	// Structured bindings enumerate every member: adding a field without extending these lists fails to compile,
	// and every field must be a plain value (no pointers, references, handles with behavior, or callables).
	const auto checkFields = []<class... T>(const T&...) {
		static_assert((kPlainField_<std::remove_cvref_t<T>> && ...));
	};
	{
		const auto& [a, b, c] = present::ContextObserved{};
		checkFields(a, b, c);
	}
	{
		const auto& [a, b] = present::SurfaceDestroyed{};
		checkFields(a, b);
	}
	{
		const auto& [a, b, c, d, e, f, g] = present::SurfaceObserved{};
		checkFields(a, b, c, d, e, f, g);
	}
	{
		const auto& [a, b, c, d, e, f, g, h, i] = present::PresentObserved{};
		checkFields(a, b, c, d, e, f, g, h, i);
	}
	SUCCEED();
}

TEST_CASE("Framework stops publishing once quiesced", "[unit][ci][framework]")
{
	ifr::Framework runtime(ifr::FrameworkConfig{.api = ipc::GraphicsApi::Vulkan});
	CHECK_FALSE(runtime.Quiescing());
	CHECK_FALSE(runtime.Services().Quiescing());
	runtime.Quiesce();
	CHECK(runtime.Quiescing());
	CHECK(runtime.Services().Quiescing());
}

namespace {
/// Device, swapchain, and present fixtures for driving the Vulkan present adapter without a real driver.
struct AdapterFixture_
{
	/// Device the adapter publishes as context 1.
	vlay::DeviceContext device{.id = 1};
	/// Swapchain published as surface 5 on that device (null handle: the assertions do not read it).
	vlay::SwapchainContext swapchain{.surfaceId = 5, .contextId = 1};
	/// Application present info for one swapchain; `pSwapchains` and `pImageIndices` point at the members below.
	VkPresentInfoKHR appInfo{};
	/// Swapchain handle the present batch names (`pSwapchains`).
	VkSwapchainKHR swapchainHandle = swapchain.swapchain;
	/// Image index the present batch names (`pImageIndices`).
	uint32_t imageIndex = 0;

	/// Builds a one-swapchain present batch for surface 5 with the given 1-based serial.
	[[nodiscard]] vlay::PresentContext MakePresent_(const uint64_t serial)
	{
		appInfo = VkPresentInfoKHR{.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
								   .swapchainCount = 1,
								   .pSwapchains = &swapchainHandle,
								   .pImageIndices = &imageIndex};
		const vlay::PresentTarget target{.surfaceId = 5, .serial = serial};
		vlay::PresentContext present(vlay::QueueContext{}, nullptr, appInfo, std::span(&target, 1));
		present.RecordDownstreamTiming((int64_t)serial * 1000, (int64_t)serial * 1000 + 10);
		return present;
	}

	/// Drives the After observers of vkCreateSwapchainKHR for the fixture swapchain with `result`, as the core does.
	void RunCreateSwapchain_(const VkResult result)
	{
		const vlay::ObserveFacets facets{.swapchain = &swapchain};
		vlay::ObserveCommand<&VkuDeviceDispatchTable::CreateSwapchainKHR>::RunAfter(device, &facets, result, VkDevice{},
																					nullptr, nullptr, nullptr);
	}

	/// Drives the Before observers of vkDestroySwapchainKHR for the fixture swapchain, as the core does.
	void RunDestroySwapchain_()
	{
		const vlay::ObserveFacets facets{.swapchain = &swapchain};
		vlay::ObserveCommand<&VkuDeviceDispatchTable::DestroySwapchainKHR>::RunBefore(device, &facets, VkDevice{},
																					  swapchainHandle, nullptr);
	}

	/// Drives the After observers of vkQueuePresentKHR for `batch` with `result`, as the core does after a present.
	void RunPresent_(const vlay::PresentContext& batch, const VkResult result)
	{
		const vlay::ObserveFacets facets{.present = &batch};
		vlay::ObserveCommand<&VkuDeviceDispatchTable::QueuePresentKHR>::RunAfter(device, &facets, result, VkQueue{},
																				 &appInfo);
	}
};

/// Installs one present adapter over `runtime` in a registry the caller keeps alive; `adapter` borrows it.
[[nodiscard]] std::unique_ptr<vlay::AdapterRegistry> MakePresentRegistry_(ifr::Framework& runtime,
																		  present::vk::VulkanPresentAdapter*& adapter)
{
	auto owned = std::make_unique<present::vk::VulkanPresentAdapter>(runtime.Services());
	adapter = owned.get();
	std::vector<std::unique_ptr<vlay::IVulkanAdapter>> list;
	list.push_back(std::move(owned));
	return std::make_unique<vlay::AdapterRegistry>(std::move(list));
}
} // namespace

TEST_CASE("Present adapter publishes normalized events on the Frame channel", "[unit][ci][framework][present]")
{
	present::FrameChannelHandler frame(0);
	std::atomic<int> ingested{0};
	frame.SetPresentHandler([&](const pmon::lin::msr::PresentSample&) { ingested.fetch_add(1); });
	ipc::RecorderReactor reactor;
	reactor.AddHandler(frame);
	reactor.Start();

	ifr::Framework runtime(
		ifr::ReadFrameworkConfig(ipc::GraphicsApi::Vulkan, EnvFrom_({{ipc::kIpcSocketEnv, reactor.SocketSpec()}})));
	present::vk::VulkanPresentAdapter* adapter = nullptr;
	const auto registry = MakePresentRegistry_(runtime, adapter);
	AdapterFixture_ fixture;
	adapter->LifecycleDeviceCreated(fixture.device);
	fixture.RunCreateSwapchain_(VK_SUCCESS);
	for (uint64_t serial = 1; serial <= 3; ++serial) {
		vlay::PresentContext batch = fixture.MakePresent_(serial);
		fixture.RunPresent_(batch, VK_SUBOPTIMAL_KHR);
	}
	REQUIRE(WaitFor([&] { return frame.Stats().presentsReceived == 3; }));
	const present::FrameChannelStats stats = frame.Stats();
	CHECK(stats.contextsObserved == 1);
	CHECK(stats.presentsIngested == 3);
	CHECK(ingested.load() == 3);
	reactor.Stop();
}

TEST_CASE("Present adapter publishes nothing once the runtime quiesced", "[unit][ci][framework][present]")
{
	present::FrameChannelHandler frame(0);
	ipc::RecorderReactor reactor;
	reactor.AddHandler(frame);
	reactor.Start();

	ifr::Framework runtime(
		ifr::ReadFrameworkConfig(ipc::GraphicsApi::Vulkan, EnvFrom_({{ipc::kIpcSocketEnv, reactor.SocketSpec()}})));
	present::vk::VulkanPresentAdapter* adapter = nullptr;
	const auto registry = MakePresentRegistry_(runtime, adapter);
	AdapterFixture_ fixture;
	runtime.Quiesce();
	adapter->LifecycleDeviceCreated(fixture.device);
	fixture.RunCreateSwapchain_(VK_SUCCESS);
	vlay::PresentContext batch = fixture.MakePresent_(1);
	fixture.RunPresent_(batch, VK_SUCCESS);
	fixture.RunDestroySwapchain_();
	// Nothing is emitted, so there is no positive signal to wait for; give any stray datagram time to arrive.
	std::this_thread::sleep_for(std::chrono::milliseconds(100));
	const present::FrameChannelStats stats = frame.Stats();
	CHECK(stats.contextsObserved == 0);
	CHECK(stats.surfacesObserved == 0);
	CHECK(stats.surfacesDestroyed == 0);
	CHECK(stats.presentsReceived == 0);
	reactor.Stop();
}

TEST_CASE("Present adapter publishes a surface only for a successful create and retires it on destroy",
		  "[unit][ci][framework][present]")
{
	present::FrameChannelHandler frame(0);
	ipc::RecorderReactor reactor;
	reactor.AddHandler(frame);
	reactor.Start();

	ifr::Framework runtime(
		ifr::ReadFrameworkConfig(ipc::GraphicsApi::Vulkan, EnvFrom_({{ipc::kIpcSocketEnv, reactor.SocketSpec()}})));
	present::vk::VulkanPresentAdapter* adapter = nullptr;
	const auto registry = MakePresentRegistry_(runtime, adapter);
	AdapterFixture_ fixture;
	adapter->LifecycleDeviceCreated(fixture.device);
	// A failed create publishes no surface, so the successful create that follows is the only one observed.
	fixture.RunCreateSwapchain_(VK_ERROR_OUT_OF_DEVICE_MEMORY);
	fixture.RunCreateSwapchain_(VK_SUCCESS);
	fixture.RunDestroySwapchain_();
	REQUIRE(WaitFor([&] { return frame.Stats().surfacesDestroyed == 1; }));
	const present::FrameChannelStats stats = frame.Stats();
	CHECK(stats.surfacesObserved == 1);
	CHECK(stats.surfacesDestroyed == 1);
	reactor.Stop();
}
