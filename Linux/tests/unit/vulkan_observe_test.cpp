// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "VulkanFakeChain.h"

#include <VulkanLayerCore/AdapterRegistry.h>
#include <VulkanLayerCore/HookSet.h>
#include <VulkanLayerCore/InterceptTable.h>
#include <VulkanLayerCore/Observe.h>

#include <catch2/catch_test_macros.hpp>

#include <vulkan/vulkan_core.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <new>
#include <span>
#include <stdexcept>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

using namespace vlaytest;
using D = VkuDeviceDispatchTable;

namespace {
/// Adapter whose Subscribe is supplied by the test; its Name() is fixed.
class ObserveAdapter : public vlay::IVulkanAdapter
{
public:
	/// Subscribe body.
	using SubscribeFn = std::function<void(vlay::HookSet&)>;

	/// Adapter named `name` that subscribes through `subscribe`.
	ObserveAdapter(std::string name, SubscribeFn subscribe)
		: name_(std::move(name))
		, subscribe_(std::move(subscribe))
	{}
	[[nodiscard]] std::string Name() const override { return name_; }
	void Subscribe(vlay::HookSet& hooks) override { subscribe_(hooks); }
private:
	/// Name() reported to the registry.
	std::string name_;
	/// Subscribe body.
	SubscribeFn subscribe_;
};

/// Owned adapter for InstallList.
std::unique_ptr<vlay::IVulkanAdapter> Adapter(std::string name, ObserveAdapter::SubscribeFn subscribe)
{
	return std::make_unique<ObserveAdapter>(std::move(name), std::move(subscribe));
}

/// Installs `list` (registration order) as the process-wide composition and returns its registry.
std::shared_ptr<const vlay::AdapterRegistry> InstallList(std::vector<std::unique_ptr<vlay::IVulkanAdapter>> list)
{
	return vlay::InstallInjectedModuleComposition({.adapters = std::move(list)});
}

/// Allocates one primary command buffer through the layer's detour.
VkCommandBuffer AllocateOne(const VkDevice device)
{
	const auto allocate =
		Resolve<PFN_vkAllocateCommandBuffers>(vlay::GetDeviceProcAddr(device, "vkAllocateCommandBuffers"));
	REQUIRE(allocate != nullptr);
	VkCommandBufferAllocateInfo info{};
	info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
	info.commandBufferCount = 1;
	VkCommandBuffer buffer = VK_NULL_HANDLE;
	REQUIRE(allocate(device, &info, &buffer) == VK_SUCCESS);
	return buffer;
}
} // namespace

TEST_CASE("observe shells forward each command once and return the downstream result", "[unit][ci][vlay]")
{
	ResetDownstream();
	FakeDriver driver;
	ExposeObserveCommands(driver);
	std::vector<std::string> journal;
	auto list = std::vector<std::unique_ptr<vlay::IVulkanAdapter>>{};
	list.push_back(Adapter("watch", [&](vlay::HookSet& hooks) {
		// VkDevice first, VkResult command: handle and output pointer arrive as pointer-to-const where complete.
		hooks.After<&D::AllocateCommandBuffers>([&](const vlay::ObserveContext& device, VkResult result, VkDevice,
													const VkCommandBufferAllocateInfo* info,
													const VkCommandBuffer* buffers) {
			journal.push_back("allocate-after");
			CHECK(result == VK_SUCCESS);
			CHECK(info->commandBufferCount == 1);
			CHECK(buffers[0] != nullptr);
			CHECK(device.Id() != 0);
		});
		// VkDevice first, void command, Before: sees the arguments the application passed.
		hooks.Before<&D::FreeCommandBuffers>(
			[&](const vlay::ObserveContext&, VkDevice, VkCommandPool, uint32_t count, const VkCommandBuffer* buffers) {
				journal.push_back("free-before");
				CHECK(count == 1);
				CHECK(buffers[0] != nullptr);
			});
		// VkCommandBuffer first, VkResult command.
		hooks.After<&D::BeginCommandBuffer>(
			[&](const vlay::ObserveContext&, VkResult result, VkCommandBuffer, const VkCommandBufferBeginInfo*) {
				journal.push_back("begin-after");
				CHECK(result == gDown.beginResult.load());
			});
		// VkCommandBuffer first, void command.
		hooks.After<&D::CmdDraw>(
			[&](const vlay::ObserveContext&, VkCommandBuffer, uint32_t vertexCount, uint32_t, uint32_t, uint32_t) {
				journal.push_back("draw-after");
				CHECK(vertexCount == 6);
			});
		// VkQueue first, VkResult command.
		hooks.After<&D::QueueSubmit>(
			[&](const vlay::ObserveContext&, VkResult result, VkQueue, uint32_t count, const VkSubmitInfo*, VkFence) {
				journal.push_back("submit-after");
				CHECK(result == VK_ERROR_TOO_MANY_OBJECTS);
				CHECK(count == 1);
			});
	}));
	auto registry = InstallList(std::move(list));
	FakeChain chain(driver);
	const VkDevice device = chain.CreateDevice(chain.CreateInstance());

	const VkCommandBuffer buffer = AllocateOne(device);
	CHECK(gDown.allocate == 1);

	const auto begin = Resolve<PFN_vkBeginCommandBuffer>(vlay::GetDeviceProcAddr(device, "vkBeginCommandBuffer"));
	REQUIRE(begin != nullptr);
	VkCommandBufferBeginInfo beginInfo{};
	beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
	CHECK(begin(buffer, &beginInfo) == VK_SUCCESS);
	CHECK(gDown.begin == 1);

	const auto draw = Resolve<PFN_vkCmdDraw>(vlay::GetDeviceProcAddr(device, "vkCmdDraw"));
	REQUIRE(draw != nullptr);
	draw(buffer, 6, 1, 0, 0);
	CHECK(gDown.draw == 1);
	CHECK(gDown.lastDrawVertices == 6);

	const VkQueue queue = FakeChain::GetQueue(device, 0);
	const auto submit = Resolve<PFN_vkQueueSubmit>(vlay::GetDeviceProcAddr(device, "vkQueueSubmit"));
	REQUIRE(submit != nullptr);
	VkSubmitInfo submitInfo{};
	submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
	submitInfo.commandBufferCount = 1;
	submitInfo.pCommandBuffers = &buffer;
	gDown.submitResult = VK_ERROR_TOO_MANY_OBJECTS;
	CHECK(submit(queue, 1, &submitInfo, VK_NULL_HANDLE) == VK_ERROR_TOO_MANY_OBJECTS);
	CHECK(gDown.submit == 1);
	CHECK(gDown.lastSubmitCount == 1);

	const auto freeBuffers = Resolve<PFN_vkFreeCommandBuffers>(vlay::GetDeviceProcAddr(device, "vkFreeCommandBuffers"));
	REQUIRE(freeBuffers != nullptr);
	freeBuffers(device, VK_NULL_HANDLE, 1, &buffer);
	CHECK(gDown.freeBuffers == 1);

	// Calls ran in this order: allocate, begin, draw, submit, free.
	CHECK(journal ==
		  std::vector<std::string>{"allocate-after", "begin-after", "draw-after", "submit-after", "free-before"});
}

TEST_CASE("observe handlers run before in registration order and after in reverse", "[unit][ci][vlay]")
{
	ResetDownstream();
	FakeDriver driver;
	ExposeObserveCommands(driver);
	std::vector<std::string> journal;
	std::vector<std::unique_ptr<vlay::IVulkanAdapter>> list;
	for (const char* name : {"first", "second"}) {
		const std::string label = name;
		list.push_back(Adapter(label, [&journal, label](vlay::HookSet& hooks) {
			hooks.Before<&D::CmdDraw>([&journal, label](const vlay::ObserveContext&, VkCommandBuffer, uint32_t,
														uint32_t, uint32_t,
														uint32_t) { journal.push_back("before:" + label); });
			hooks.After<&D::CmdDraw>([&journal, label](const vlay::ObserveContext&, VkCommandBuffer, uint32_t, uint32_t,
													   uint32_t, uint32_t) { journal.push_back("after:" + label); });
		}));
	}
	auto registry = InstallList(std::move(list));
	FakeChain chain(driver);
	const VkDevice device = chain.CreateDevice(chain.CreateInstance());
	const VkCommandBuffer buffer = AllocateOne(device);

	Resolve<PFN_vkCmdDraw>(vlay::GetDeviceProcAddr(device, "vkCmdDraw"))(buffer, 3, 1, 0, 0);
	CHECK(journal == std::vector<std::string>{"before:first", "before:second", "after:second", "after:first"});
}

TEST_CASE("observe handler exceptions are isolated, counted, and the call is still forwarded once", "[unit][ci][vlay]")
{
	ResetDownstream();
	FakeDriver driver;
	ExposeObserveCommands(driver);
	std::vector<std::string> journal;
	std::vector<std::unique_ptr<vlay::IVulkanAdapter>> list;
	list.push_back(Adapter("thrower", [](vlay::HookSet& hooks) {
		hooks.Before<&D::QueueSubmit>([](const vlay::ObserveContext&, VkQueue, uint32_t, const VkSubmitInfo*, VkFence) {
			throw std::runtime_error("before boom");
		});
		hooks.After<&D::QueueSubmit>([](const vlay::ObserveContext&, VkResult, VkQueue, uint32_t, const VkSubmitInfo*,
										VkFence) { throw std::bad_alloc(); });
	}));
	list.push_back(Adapter("witness", [&journal](vlay::HookSet& hooks) {
		hooks.Before<&D::QueueSubmit>([&journal](const vlay::ObserveContext&, VkQueue, uint32_t, const VkSubmitInfo*,
												 VkFence) { journal.push_back("witness-before"); });
		hooks.After<&D::QueueSubmit>([&journal](const vlay::ObserveContext&, VkResult, VkQueue, uint32_t,
												const VkSubmitInfo*, VkFence) { journal.push_back("witness-after"); });
	}));
	auto registry = InstallList(std::move(list));
	FakeChain chain(driver);
	const VkDevice device = chain.CreateDevice(chain.CreateInstance());
	const VkQueue queue = FakeChain::GetQueue(device, 0);
	VkSubmitInfo submitInfo{};
	submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
	const auto submit = Resolve<PFN_vkQueueSubmit>(vlay::GetDeviceProcAddr(device, "vkQueueSubmit"));
	REQUIRE(submit != nullptr);

	gDown.submitResult = VK_SUCCESS;
	CHECK(submit(queue, 1, &submitInfo, VK_NULL_HANDLE) == VK_SUCCESS);
	CHECK(gDown.submit == 1);
	// Both thrower hooks failed, yet the witness on each timing still ran (its Before before the forward).
	CHECK(journal == std::vector<std::string>{"witness-before", "witness-after"});
	CHECK(registry->ExceptionCount(0, vlay::ObserveKeyOf<&D::QueueSubmit, vlay::ObserveTiming::Before>()) == 1);
	CHECK(registry->ExceptionCount(0, vlay::ObserveKeyOf<&D::QueueSubmit, vlay::ObserveTiming::After>()) == 1);
	CHECK(registry->ExceptionCount(1, vlay::ObserveKeyOf<&D::QueueSubmit, vlay::ObserveTiming::Before>()) == 0);
}

TEST_CASE("observe resolvers hand out the detour only for a known device whose downstream exposes the command",
		  "[unit][ci][vlay]")
{
	ResetDownstream();
	FakeDriver driver;
	ExposeObserveCommands(driver);
	std::vector<std::unique_ptr<vlay::IVulkanAdapter>> list;
	list.push_back(Adapter("watch", [](vlay::HookSet& hooks) {
		hooks.After<&D::CmdDraw>(
			[](const vlay::ObserveContext&, VkCommandBuffer, uint32_t, uint32_t, uint32_t, uint32_t) {});
	}));
	auto registry = InstallList(std::move(list));
	FakeChain chain(driver);
	const VkPhysicalDevice physicalDevice = chain.CreateInstance();
	const VkDevice device = chain.CreateDevice(physicalDevice);
	const VkInstance instance = chain.instance;

	const PFN_vkVoidFunction downstreamDraw = reinterpret_cast<PFN_vkVoidFunction>(FakeDraw);
	const PFN_vkVoidFunction fromDevice = vlay::GetDeviceProcAddr(device, "vkCmdDraw");
	REQUIRE(fromDevice != nullptr);
	CHECK(fromDevice != downstreamDraw);

	// An unknown device: no context, so no observe detour (the loader never hands us such a device in production).
	void* unknownSlot = nullptr;
	const auto unknownDevice = reinterpret_cast<VkDevice>(&unknownSlot);
	CHECK(vlay::GetDeviceProcAddr(unknownDevice, "vkCmdDraw") == nullptr);

	// Global lookup (no instance) cannot route an observe command.
	CHECK(vlay::GetInstanceProcAddr(VK_NULL_HANDLE, "vkCmdDraw") == nullptr);
	// Instance lookup: the downstream instance must expose the command, otherwise the answer is downstream's (null).
	CHECK(vlay::GetInstanceProcAddr(instance, "vkCmdDraw") == nullptr);
	driver.instanceExposesDeviceCommands = true;
	CHECK(vlay::GetInstanceProcAddr(instance, "vkCmdDraw") != nullptr);
	CHECK(vlay::GetInstanceProcAddr(instance, "vkCmdDraw") != downstreamDraw);
	driver.instanceExposesDeviceCommands = false;

	// Once the observer is removed, the same lookup answers with downstream's pointer.
	registry.reset();
	InstallList({});
	CHECK(vlay::GetDeviceProcAddr(device, "vkCmdDraw") == downstreamDraw);
}

TEST_CASE("observe detours stop forwarding to handlers once their registry is retracted", "[unit][ci][vlay]")
{
	ResetDownstream();
	FakeDriver driver;
	ExposeObserveCommands(driver);
	int observed = 0;
	std::vector<std::unique_ptr<vlay::IVulkanAdapter>> list;
	list.push_back(Adapter("watch", [&observed](vlay::HookSet& hooks) {
		hooks.Before<&D::CmdDraw>([&observed](const vlay::ObserveContext&, VkCommandBuffer, uint32_t, uint32_t,
											  uint32_t, uint32_t) { ++observed; });
	}));
	auto registry = InstallList(std::move(list));
	FakeChain chain(driver);
	const VkDevice device = chain.CreateDevice(chain.CreateInstance());
	const VkCommandBuffer buffer = AllocateOne(device);
	const auto draw = Resolve<PFN_vkCmdDraw>(vlay::GetDeviceProcAddr(device, "vkCmdDraw"));
	draw(buffer, 1, 1, 0, 0);
	CHECK(observed == 1);

	// The application may keep the detour it was handed. After retraction it forwards and nothing else.
	InstallList({});
	registry.reset();
	draw(buffer, 1, 1, 0, 0);
	CHECK(observed == 1);
	CHECK(gDown.draw == 2);
}

TEST_CASE("observe rows: one row per command shared by its adapters, served by the registry only", "[unit][ci][vlay]")
{
	std::vector<std::unique_ptr<vlay::IVulkanAdapter>> list;
	list.push_back(Adapter("first", [](vlay::HookSet& hooks) {
		hooks.After<&D::CmdDraw>(
			[](const vlay::ObserveContext&, VkCommandBuffer, uint32_t, uint32_t, uint32_t, uint32_t) {});
	}));
	list.push_back(Adapter("second", [](vlay::HookSet& hooks) {
		hooks.After<&D::CmdDraw>(
			[](const vlay::ObserveContext&, VkCommandBuffer, uint32_t, uint32_t, uint32_t, uint32_t) {});
	}));
	const vlay::AdapterRegistry registry(std::move(list));
	const std::span<const vlay::InterceptRow> rows = registry.ObserveRows();
	REQUIRE(rows.size() == 1);
	CHECK(std::string(rows[0].name) == "vkCmdDraw");
	CHECK(rows[0].observe);
	CHECK(rows[0].scope == vlay::InterceptScope::Device);
	CHECK(!rows[0].coreRequired);
	// Both timing keys, whichever timings were subscribed: the row's describe output does not change with the timing.
	REQUIRE(rows[0].hooks.size() == 2);
	CHECK(std::string(rows[0].hooks[0]->name()) == "Before:vkCmdDraw");
	CHECK(std::string(rows[0].hooks[1]->name()) == "After:vkCmdDraw");
	CHECK(registry.FindObserveRow("vkCmdDraw") == &rows[0]);
	CHECK(registry.FindObserveRow("vkCmdDispatch") == nullptr);
	CHECK(registry.IsSubscribed(vlay::ObserveKeyOf<&D::CmdDraw, vlay::ObserveTiming::After>()));
	CHECK(!registry.IsSubscribed(vlay::ObserveKeyOf<&D::CmdDraw, vlay::ObserveTiming::Before>()));
	CHECK(vlay::FindInterceptRow("vkCmdDraw", &registry) == &rows[0]);
	CHECK(vlay::FindInterceptRow("vkCmdDraw", nullptr) == nullptr);
}

TEST_CASE("observe rows are named by timing and entry point, sorted by name", "[unit][ci][vlay]")
{
	std::vector<std::unique_ptr<vlay::IVulkanAdapter>> list;
	list.push_back(Adapter("names", [](vlay::HookSet& hooks) {
		// Generic handlers accept the declared arguments; the names come from the dispatch table members.
		hooks.After<&D::QueueSubmit2>([](auto&&...) {});
		hooks.Before<&D::CmdDrawMeshTasksIndirectCountEXT>([](auto&&...) {});
		hooks.After<&D::CmdDraw>([](auto&&...) {});
	}));
	const vlay::AdapterRegistry registry(std::move(list));
	const std::span<const vlay::InterceptRow> rows = registry.ObserveRows();
	REQUIRE(rows.size() == 3);
	CHECK(std::string(rows[0].name) == "vkCmdDraw");
	CHECK(std::string(rows[1].name) == "vkCmdDrawMeshTasksIndirectCountEXT");
	CHECK(std::string(rows[2].name) == "vkQueueSubmit2");
	CHECK(std::string(rows[1].hooks[0]->name()) == "Before:vkCmdDrawMeshTasksIndirectCountEXT");
	CHECK(std::string(rows[2].hooks[1]->name()) == "After:vkQueueSubmit2");
}

TEST_CASE("observe accepts core-observable commands and rejects other core-owned ones", "[unit][ci][vlay]")
{
	std::vector<std::unique_ptr<vlay::IVulkanAdapter>> list;
	list.push_back(Adapter("presenter", [](vlay::HookSet& hooks) {
		// Core-observable: the core detour runs the handler, so the present row (not an observe row) carries it.
		hooks.After<&D::QueuePresentKHR>(
			[](const vlay::ObserveContext&, VkResult, VkQueue, const VkPresentInfoKHR*) {});
		// Core-owned and not observable: the subscription is dropped; the adapter keeps its other hooks.
		hooks.Before<&D::GetDeviceQueue>([](const vlay::ObserveContext&, VkDevice, auto&&...) {});
	}));
	const vlay::AdapterRegistry registry(std::move(list));
	CHECK(registry.AdapterCount() == 1);
	CHECK(registry.ObserveRows().empty());
	CHECK(registry.IsSubscribed(vlay::ObserveKeyOf<&D::QueuePresentKHR, vlay::ObserveTiming::After>()));
	CHECK(!registry.IsSubscribed(vlay::ObserveKeyOf<&D::GetDeviceQueue, vlay::ObserveTiming::Before>()));
	const vlay::InterceptRow* present = vlay::FindInterceptRow("vkQueuePresentKHR", &registry);
	REQUIRE(present != nullptr);
	CHECK(!present->observe);
	CHECK(present->coreObservable);
	CHECK(present->coreRequired == false);
	CHECK(vlay::IsInterceptEnabled(*present, &registry));
	const vlay::InterceptRow* queue = vlay::FindInterceptRow("vkGetDeviceQueue", &registry);
	REQUIRE(queue != nullptr);
	CHECK(!queue->coreObservable);
	// The queue row shares the present hooks, so a present observer also turns on queue identity (queues route
	// presents).
	CHECK(vlay::IsInterceptEnabled(*queue, &registry));
}

TEST_CASE("core-observable rows enable for their observers and get no observe row", "[unit][ci][vlay]")
{
	std::vector<std::unique_ptr<vlay::IVulkanAdapter>> list;
	list.push_back(Adapter("swapchains", [](vlay::HookSet& hooks) {
		hooks.Before<&D::CreateSwapchainKHR>([](auto&&...) {});
		hooks.After<&D::DestroySwapchainKHR>([](auto&&...) {});
	}));
	const vlay::AdapterRegistry registry(std::move(list));
	CHECK(registry.ObserveRows().empty());
	for (const char* name : {"vkCreateSwapchainKHR", "vkDestroySwapchainKHR"}) {
		const vlay::InterceptRow* row = vlay::FindInterceptRow(name, &registry);
		REQUIRE(row != nullptr);
		CHECK(row->coreObservable);
		CHECK(!row->observe);
		CHECK(vlay::IsInterceptEnabled(*row, &registry));
	}
	// A present row with no observer and no present hooks stays off (it still serves nothing else here).
	const vlay::InterceptRow* present = vlay::FindInterceptRow("vkQueuePresentKHR", &registry);
	REQUIRE(present != nullptr);
	CHECK(!vlay::IsInterceptEnabled(*present, &registry));
}

TEST_CASE("a repeated observe subscription drops the whole adapter's hooks", "[unit][ci][vlay]")
{
	std::vector<std::unique_ptr<vlay::IVulkanAdapter>> list;
	list.push_back(Adapter("twice", [](vlay::HookSet& hooks) {
		hooks.Before<&D::CmdDraw>(
			[](const vlay::ObserveContext&, VkCommandBuffer, uint32_t, uint32_t, uint32_t, uint32_t) {});
		hooks.After<&D::CmdDraw>(
			[](const vlay::ObserveContext&, VkCommandBuffer, uint32_t, uint32_t, uint32_t, uint32_t) {});
		hooks.After<&D::CmdDraw>(
			[](const vlay::ObserveContext&, VkCommandBuffer, uint32_t, uint32_t, uint32_t, uint32_t) {});
	}));
	const vlay::AdapterRegistry registry(std::move(list));
	CHECK(registry.AdapterCount() == 1);
	CHECK(registry.ObserveRows().empty());
	CHECK(!registry.IsSubscribed(vlay::ObserveKeyOf<&D::CmdDraw, vlay::ObserveTiming::Before>()));
	CHECK(registry.ExceptionCount(0, nullptr) == 1);
}

TEST_CASE("observe handler argument types: handles stay, complete pointees become pointer-to-const", "[unit][ci][vlay]")
{
	using vlay::detail::ObservedArg;
	static_assert(std::is_same_v<ObservedArg<VkCommandBuffer>::Type, VkCommandBuffer>);
	static_assert(std::is_same_v<ObservedArg<VkBuffer>::Type, VkBuffer>);
	static_assert(std::is_same_v<ObservedArg<VkQueue>::Type, VkQueue>);
	static_assert(std::is_same_v<ObservedArg<VkCommandBuffer*>::Type, const VkCommandBuffer*>);
	static_assert(std::is_same_v<ObservedArg<const VkSubmitInfo*>::Type, const VkSubmitInfo*>);
	static_assert(std::is_same_v<ObservedArg<void**>::Type, void* const*>);
	static_assert(std::is_same_v<ObservedArg<void*>::Type, void*>);
	static_assert(std::is_same_v<ObservedArg<uint32_t>::Type, uint32_t>);

	// The handler types the shells expose: the output buffer array of vkAllocateCommandBuffers is pointer-to-const,
	// and an After handler of a VkResult command takes the result after the context.
	using AllocateAfter =
		vlay::ObserveCommand<&D::AllocateCommandBuffers>::template Handler<vlay::ObserveTiming::After>;
	static_assert(std::is_same_v<AllocateAfter, void(const vlay::ObserveContext&, VkResult, VkDevice,
													 const VkCommandBufferAllocateInfo*, const VkCommandBuffer*)>);
	using DrawBefore = vlay::ObserveCommand<&D::CmdDraw>::template Handler<vlay::ObserveTiming::Before>;
	static_assert(std::is_same_v<DrawBefore, void(const vlay::ObserveContext&, VkCommandBuffer, uint32_t, uint32_t,
												  uint32_t, uint32_t)>);
	CHECK(true);
}

TEST_CASE("an unroutable first handle logs once, forwards nothing, and returns initialization failed",
		  "[unit][ci][vlay]")
{
	ResetDownstream();
	FakeDriver driver;
	ExposeObserveCommands(driver);
	std::vector<std::unique_ptr<vlay::IVulkanAdapter>> list;
	list.push_back(Adapter("watch", [](vlay::HookSet& hooks) {
		hooks.Before<&D::BeginCommandBuffer>(
			[](const vlay::ObserveContext&, VkCommandBuffer, const VkCommandBufferBeginInfo*) {});
		hooks.After<&D::CmdDraw>(
			[](const vlay::ObserveContext&, VkCommandBuffer, uint32_t, uint32_t, uint32_t, uint32_t) {});
	}));
	auto registry = InstallList(std::move(list));
	FakeChain chain(driver);
	const VkDevice device = chain.CreateDevice(chain.CreateInstance());

	// A command buffer the layer never saw: its loader dispatch slot holds no device.
	void* unknownSlot = nullptr;
	const auto unknownBuffer = reinterpret_cast<VkCommandBuffer>(&unknownSlot);
	const auto draw = Resolve<PFN_vkCmdDraw>(vlay::GetDeviceProcAddr(device, "vkCmdDraw"));
	const auto begin = Resolve<PFN_vkBeginCommandBuffer>(vlay::GetDeviceProcAddr(device, "vkBeginCommandBuffer"));
	REQUIRE(draw != nullptr);
	REQUIRE(begin != nullptr);
	VkCommandBufferBeginInfo beginInfo{};
	beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;

	draw(unknownBuffer, 1, 1, 0, 0);
	CHECK(begin(unknownBuffer, &beginInfo) == VK_ERROR_INITIALIZATION_FAILED);
	CHECK(gDown.draw == 0);
	CHECK(gDown.begin == 0);
}

TEST_CASE("observe detours are safe to call from many threads at once", "[unit][ci][vlay]")
{
	ResetDownstream();
	FakeDriver driver;
	ExposeObserveCommands(driver);
	std::atomic<int> before{0};
	std::atomic<int> after{0};
	std::vector<std::unique_ptr<vlay::IVulkanAdapter>> list;
	list.push_back(Adapter("counter", [&](vlay::HookSet& hooks) {
		hooks.Before<&D::CmdDraw>([&before](const vlay::ObserveContext&, VkCommandBuffer, uint32_t, uint32_t, uint32_t,
											uint32_t) { ++before; });
		hooks.After<&D::CmdDraw>([&after](const vlay::ObserveContext&, VkCommandBuffer, uint32_t, uint32_t, uint32_t,
										  uint32_t) { ++after; });
	}));
	auto registry = InstallList(std::move(list));
	FakeChain chain(driver);
	const VkDevice device = chain.CreateDevice(chain.CreateInstance());
	const VkCommandBuffer buffer = AllocateOne(device);
	const auto draw = Resolve<PFN_vkCmdDraw>(vlay::GetDeviceProcAddr(device, "vkCmdDraw"));

	constexpr int kThreads = 4;
	constexpr int kCallsPerThread = 2000;
	std::vector<std::thread> threads;
	for (int t = 0; t < kThreads; ++t) {
		threads.emplace_back([&] {
			for (int i = 0; i < kCallsPerThread; ++i) {
				draw(buffer, 1, 1, 0, 0);
			}
		});
	}
	for (std::thread& thread : threads) {
		thread.join();
	}
	CHECK(before == kThreads * kCallsPerThread);
	CHECK(after == kThreads * kCallsPerThread);
	CHECK(gDown.draw == kThreads * kCallsPerThread);
}

namespace {
/// Plain observe handler of vkCmdDraw (the same at either timing).
using DrawPlainFn = void (*)(const vlay::ObserveContext&, VkCommandBuffer, uint32_t, uint32_t, uint32_t, uint32_t);
/// Instrument handler of vkCmdDraw (the same at either timing).
using DrawInstrumentFn = void (*)(const vlay::InstrumentContext&, VkCommandBuffer, uint32_t, uint32_t, uint32_t,
								  uint32_t);
/// The old instrument shape, which received the full device context: no longer accepted as an instrument.
using DrawDeviceFn = void (*)(const vlay::DeviceContext&, VkCommandBuffer, uint32_t, uint32_t, uint32_t, uint32_t);
/// Instrument handler of vkBeginCommandBuffer after the call (allowed: the buffer is recording).
using BeginInstrumentAfterFn = void (*)(const vlay::InstrumentContext&, VkResult, VkCommandBuffer,
										const VkCommandBufferBeginInfo*);
/// Instrument handler of vkBeginCommandBuffer before the call (denied: the buffer is not recording yet).
using BeginInstrumentBeforeFn = void (*)(const vlay::InstrumentContext&, VkCommandBuffer,
										 const VkCommandBufferBeginInfo*);
/// Instrument handler of vkEndCommandBuffer before the call (allowed: the buffer is still recording).
using EndInstrumentBeforeFn = void (*)(const vlay::InstrumentContext&, VkCommandBuffer);
/// Instrument handler of vkEndCommandBuffer after the call (denied: the buffer is no longer recording).
using EndInstrumentAfterFn = void (*)(const vlay::InstrumentContext&, VkResult, VkCommandBuffer);
/// Instrument handler of vkResetCommandBuffer before the call (denied at either timing).
using ResetInstrumentFn = void (*)(const vlay::InstrumentContext&, VkCommandBuffer, VkCommandBufferResetFlags);
/// Instrument handler of vkQueueSubmit (denied: the first argument is a queue, not a command buffer).
using QueueInstrumentFn = void (*)(const vlay::InstrumentContext&, VkResult, VkQueue, uint32_t, const VkSubmitInfo*,
								   VkFence);
/// Plain handler of vkQueueSubmit after the call.
using QueuePlainAfterFn = void (*)(const vlay::ObserveContext&, VkResult, VkQueue, uint32_t, const VkSubmitInfo*,
								   VkFence);
} // namespace

// Compile-time rules of observe and record: accepted shapes and rejected ones, checked by ObserveAccepts and by the
// HookSet method constraints. A rejected subscription does not compile, so these checks keep the rules reviewable.
static_assert(vlay::ObserveAccepts<&D::CmdDraw, vlay::ObserveTiming::Before, false, DrawPlainFn>);
static_assert(vlay::ObserveAccepts<&D::CmdDraw, vlay::ObserveTiming::Before, true, DrawInstrumentFn>);
static_assert(vlay::ObserveAccepts<&D::CmdDraw, vlay::ObserveTiming::After, true, DrawInstrumentFn>);
static_assert(vlay::ObserveAccepts<&D::QueueSubmit, vlay::ObserveTiming::After, false, QueuePlainAfterFn>);
static_assert(vlay::ObserveAccepts<&D::BeginCommandBuffer, vlay::ObserveTiming::After, true, BeginInstrumentAfterFn>);
static_assert(vlay::ObserveAccepts<&D::EndCommandBuffer, vlay::ObserveTiming::Before, true, EndInstrumentBeforeFn>);
// A plain handler takes the observe view, never the instrument view.
static_assert(!vlay::ObserveAccepts<&D::CmdDraw, vlay::ObserveTiming::Before, false, DrawInstrumentFn>);
// An instrument handler may take the observe view too: InstrumentContext derives from it, so the narrower view of the
// same call is accepted (and can neither insert nor reach the instrument surface).
static_assert(vlay::ObserveAccepts<&D::CmdDraw, vlay::ObserveTiming::Before, true, DrawPlainFn>);
// An instrument handler that takes the full device context no longer satisfies the instrument forms: it has no Insert,
// and no dispatch table is reachable through the instrument view.
static_assert(!vlay::ObserveAccepts<&D::CmdDraw, vlay::ObserveTiming::Before, true, DrawDeviceFn>);
static_assert(!vlay::ObserveAccepts<&D::CmdDraw, vlay::ObserveTiming::After, true, DrawDeviceFn>);
// Instrument handlers need a command buffer first argument.
static_assert(!vlay::ObserveAccepts<&D::QueueSubmit, vlay::ObserveTiming::After, true, QueueInstrumentFn>);
// The deny list: Begin before, End after, and Reset at either timing.
static_assert(
	!vlay::ObserveAccepts<&D::BeginCommandBuffer, vlay::ObserveTiming::Before, true, BeginInstrumentBeforeFn>);
static_assert(!vlay::ObserveAccepts<&D::EndCommandBuffer, vlay::ObserveTiming::After, true, EndInstrumentAfterFn>);
static_assert(!vlay::ObserveAccepts<&D::ResetCommandBuffer, vlay::ObserveTiming::Before, true, ResetInstrumentFn>);
static_assert(!vlay::ObserveAccepts<&D::ResetCommandBuffer, vlay::ObserveTiming::After, true, ResetInstrumentFn>);
// The HookSet methods carry the same constraints. The checks take the handler type as a template parameter, so an
// unsupported call is a substitution failure (false) rather than a hard error.
template <typename Fn>
concept CanAfterPlain_ = requires(vlay::HookSet& hooks, Fn fn) { hooks.After<&D::CmdDraw>(fn); };
template <typename Fn>
concept CanInstrumentBeforeDraw_ = requires(vlay::HookSet& hooks, Fn fn) { hooks.InstrumentBefore<&D::CmdDraw>(fn); };
template <typename Fn>
concept CanInstrumentBeforeBegin_ =
	requires(vlay::HookSet& hooks, Fn fn) { hooks.InstrumentBefore<&D::BeginCommandBuffer>(fn); };
template <typename Fn>
concept CanInstrumentAfterEnd_ =
	requires(vlay::HookSet& hooks, Fn fn) { hooks.InstrumentAfter<&D::EndCommandBuffer>(fn); };
static_assert(CanInstrumentBeforeDraw_<DrawInstrumentFn>);
static_assert(!CanInstrumentBeforeDraw_<DrawDeviceFn>);
static_assert(!CanAfterPlain_<DrawInstrumentFn>);
static_assert(!CanInstrumentBeforeBegin_<BeginInstrumentBeforeFn>);
static_assert(!CanInstrumentAfterEnd_<EndInstrumentAfterFn>);

// Insert takes only the allowlisted commands (kInstrumentCommand). The check passes no arguments: an unallowed command
// fails at the requires clause, before the argument types matter.
template <typename Ctx, auto Member>
concept CanInsert_ = requires(const Ctx& ctx) { ctx.template Insert<Member>(); };
static_assert(CanInsert_<vlay::InstrumentContext, &D::CmdWriteTimestamp>);
static_assert(CanInsert_<vlay::InstrumentContext, &D::CmdInsertDebugUtilsLabelEXT>);
static_assert(!CanInsert_<vlay::InstrumentContext, &D::CmdDraw>);
static_assert(!CanInsert_<vlay::InstrumentContext, &D::CmdPipelineBarrier>);
static_assert(!CanInsert_<vlay::InstrumentContext, &D::QueueSubmit>);
// The observe view has no Insert at all.
static_assert(!CanInsert_<vlay::ObserveContext, &D::CmdWriteTimestamp>);

// Query and Enumerate take only the allowlisted commands (kObserveQuery). Like CanInsert_, a missing constraint is the
// only reason these fail, so the checks pass no arguments.
template <auto Member>
concept CanQuery_ = requires(const vlay::ObserveContext& ctx) { ctx.template Query<Member>(); };
template <auto Member>
concept CanEnumerate_ = requires(const vlay::ObserveContext& ctx) { ctx.template Enumerate<Member>(); };
static_assert(CanQuery_<&VkuDeviceDispatchTable::GetSwapchainImagesKHR>);
static_assert(CanQuery_<&VkuInstanceDispatchTable::GetPhysicalDeviceProperties>);
static_assert(CanEnumerate_<&VkuDeviceDispatchTable::GetSwapchainImagesKHR>);
static_assert(!CanQuery_<&D::QueueSubmit>);
static_assert(!CanQuery_<&D::CmdDraw>);
static_assert(!CanEnumerate_<&D::CmdDraw>);

TEST_CASE("core-observable present: observers bracket the downstream present with the present facet",
		  "[unit][ci][vlay]")
{
	FakeDriver driver;
	std::vector<std::string> journal;
	std::vector<std::unique_ptr<vlay::IVulkanAdapter>> list;
	list.push_back(Adapter("presenter", [&journal](vlay::HookSet& hooks) {
		hooks.Before<&D::QueuePresentKHR>(
			[&journal](const vlay::ObserveContext& ctx, VkQueue, const VkPresentInfoKHR* info) {
				journal.push_back("before");
				CHECK(ctx.Present() != nullptr);
				CHECK(ctx.Swapchain() == nullptr);
				CHECK(info->swapchainCount == 1);
				if (ctx.Present() != nullptr) {
					// Before any downstream timing, and before the stages edit the present.
					CHECK(ctx.Present()->SwapchainCount() == 1);
					CHECK(ctx.Present()->DownstreamStartNs() == 0);
				}
			});
		hooks.After<&D::QueuePresentKHR>(
			[&journal](const vlay::ObserveContext& ctx, VkResult result, VkQueue, const VkPresentInfoKHR*) {
				journal.push_back("after:" + std::to_string((int)result));
				CHECK(ctx.Present() != nullptr);
				if (ctx.Present() != nullptr) {
					CHECK(ctx.Present()->TargetAt(0).serial >= 1);
					CHECK(ctx.Present()->DownstreamStartNs() > 0);
					CHECK(ctx.Present()->DownstreamEndNs() >= ctx.Present()->DownstreamStartNs());
				}
			});
	}));
	const auto registry = InstallList(std::move(list));
	FakeChain chain(driver);
	const VkDevice device = chain.CreateDevice(chain.CreateInstance());
	const VkQueue queue = FakeChain::GetQueue(device, 0);
	const VkSwapchainKHR swapchain = FakeChain::CreateSwapchain(device, VK_IMAGE_USAGE_TRANSFER_DST_BIT);
	CHECK(FakeChain::Present(device, queue, swapchain) == VK_SUBOPTIMAL_KHR);
	CHECK(journal == std::vector<std::string>{"before", "after:" + std::to_string((int)VK_SUBOPTIMAL_KHR)});
	FakeChain::DestroySwapchain(device, swapchain);
	FakeChain::DestroyDevice(device);
}

TEST_CASE("core-observable swapchains: create sees the effective facts, destroy the retired ones, in order",
		  "[unit][ci][vlay]")
{
	FakeDriver driver;
	std::vector<std::string> journal;
	std::vector<uint32_t> surfaces;
	const auto observer = [&journal, &surfaces](const std::string& label) {
		return Adapter(label, [&journal, &surfaces, label](vlay::HookSet& hooks) {
			hooks.Before<&D::CreateSwapchainKHR>([&journal, label](const vlay::ObserveContext& ctx, VkDevice,
																   const VkSwapchainCreateInfoKHR* info, auto&&...) {
				journal.push_back(label + ":create-before");
				CHECK(ctx.Swapchain() == nullptr);
				CHECK(info->imageUsage == VK_IMAGE_USAGE_TRANSFER_DST_BIT);
			});
			hooks.After<&D::CreateSwapchainKHR>(
				[&journal, &surfaces, label](const vlay::ObserveContext& ctx, VkResult result, VkDevice,
											 const VkSwapchainCreateInfoKHR* info, auto&&...) {
					journal.push_back(label + ":create-after");
					CHECK(result == VK_SUCCESS);
					CHECK(info->imageUsage == VK_IMAGE_USAGE_TRANSFER_DST_BIT);
					const vlay::SwapchainContext* swapchain = ctx.Swapchain();
					REQUIRE(swapchain != nullptr);
					CHECK(swapchain->extent.width == 640);
					CHECK(swapchain->imageUsage == VK_IMAGE_USAGE_TRANSFER_DST_BIT);
					surfaces.push_back(swapchain->surfaceId);
				});
			hooks.Before<&D::DestroySwapchainKHR>(
				[&journal, &surfaces, label](const vlay::ObserveContext& ctx, VkDevice, VkSwapchainKHR, auto&&...) {
					journal.push_back(label + ":destroy-before");
					const vlay::SwapchainContext* swapchain = ctx.Swapchain();
					REQUIRE(swapchain != nullptr);
					CHECK(swapchain->surfaceId == surfaces.front());
				});
			hooks.After<&D::DestroySwapchainKHR>(
				[&journal, label](const vlay::ObserveContext&, VkDevice, VkSwapchainKHR, auto&&...) {
					journal.push_back(label + ":destroy-after");
				});
		});
	};
	std::vector<std::unique_ptr<vlay::IVulkanAdapter>> list;
	list.push_back(observer("a"));
	list.push_back(observer("b"));
	const auto registry = InstallList(std::move(list));
	FakeChain chain(driver);
	const VkDevice device = chain.CreateDevice(chain.CreateInstance());
	const VkSwapchainKHR swapchain = FakeChain::CreateSwapchain(device, VK_IMAGE_USAGE_TRANSFER_DST_BIT);
	// Before in registration order, After in reverse (nesting around the downstream create).
	CHECK(journal ==
		  std::vector<std::string>{"a:create-before", "b:create-before", "b:create-after", "a:create-after"});
	journal.clear();
	FakeChain::DestroySwapchain(device, swapchain);
	// Destroy Before runs in reverse (teardown unwinds the build order), then After (reverse as always).
	CHECK(journal ==
		  std::vector<std::string>{"b:destroy-before", "a:destroy-before", "b:destroy-after", "a:destroy-after"});
	FakeChain::DestroyDevice(device);
}

TEST_CASE("core-observable destroy of an untracked swapchain runs the observers with no facet", "[unit][ci][vlay]")
{
	FakeDriver driver;
	std::vector<std::string> journal;
	std::vector<std::unique_ptr<vlay::IVulkanAdapter>> list;
	list.push_back(Adapter("probe", [&journal](vlay::HookSet& hooks) {
		hooks.Before<&D::DestroySwapchainKHR>(
			[&journal](const vlay::ObserveContext& ctx, VkDevice, VkSwapchainKHR swapchain, auto&&...) {
				journal.push_back("before");
				CHECK(ctx.Swapchain() == nullptr);
				CHECK(swapchain == reinterpret_cast<VkSwapchainKHR>(0x7777));
			});
		hooks.After<&D::DestroySwapchainKHR>(
			[&journal](const vlay::ObserveContext& ctx, VkDevice, VkSwapchainKHR, auto&&...) {
				journal.push_back("after");
				CHECK(ctx.Swapchain() == nullptr);
			});
	}));
	const auto registry = InstallList(std::move(list));
	FakeChain chain(driver);
	const VkDevice device = chain.CreateDevice(chain.CreateInstance());
	FakeChain::DestroySwapchain(device, reinterpret_cast<VkSwapchainKHR>(0x7777));
	CHECK(journal == std::vector<std::string>{"before", "after"});
	FakeChain::DestroyDevice(device);
}

TEST_CASE("core-observable create that fails: After sees the failure and no swapchain facet", "[unit][ci][vlay]")
{
	FakeDriver driver;
	driver.createResult = VK_ERROR_OUT_OF_DEVICE_MEMORY;
	std::vector<std::string> journal;
	std::vector<std::unique_ptr<vlay::IVulkanAdapter>> list;
	list.push_back(Adapter("probe", [&journal](vlay::HookSet& hooks) {
		hooks.Before<&D::CreateSwapchainKHR>(
			[&journal](const vlay::ObserveContext& ctx, VkDevice, const VkSwapchainCreateInfoKHR*, auto&&...) {
				journal.push_back("before");
				CHECK(ctx.Swapchain() == nullptr);
			});
		hooks.After<&D::CreateSwapchainKHR>([&journal](const vlay::ObserveContext& ctx, VkResult result, VkDevice,
													   const VkSwapchainCreateInfoKHR*, auto&&...) {
			journal.push_back("after:" + std::to_string((int)result));
			CHECK(ctx.Swapchain() == nullptr);
		});
	}));
	const auto registry = InstallList(std::move(list));
	FakeChain chain(driver);
	const VkDevice device = chain.CreateDevice(chain.CreateInstance());
	const auto create = Resolve<PFN_vkCreateSwapchainKHR>(vlay::GetDeviceProcAddr(device, "vkCreateSwapchainKHR"));
	REQUIRE(create != nullptr);
	VkSwapchainCreateInfoKHR info{};
	info.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
	info.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
	info.imageExtent = {.width = 640, .height = 480};
	VkSwapchainKHR swapchain = VK_NULL_HANDLE;
	CHECK(create(device, &info, nullptr, &swapchain) == VK_ERROR_OUT_OF_DEVICE_MEMORY);
	CHECK(journal == std::vector<std::string>{"before", "after:" + std::to_string((int)VK_ERROR_OUT_OF_DEVICE_MEMORY)});
	FakeChain::DestroyDevice(device);
}

TEST_CASE("core-observable leaked swapchains get a synthetic destroy pair before their device goes", "[unit][ci][vlay]")
{
	FakeDriver driver;
	std::vector<std::string> journal;
	std::vector<std::unique_ptr<vlay::IVulkanAdapter>> list;
	list.push_back(Adapter("probe", [&journal](vlay::HookSet& hooks) {
		hooks.Before<&D::DestroySwapchainKHR>([&journal](const vlay::ObserveContext& ctx, VkDevice,
														 VkSwapchainKHR swapchain,
														 const VkAllocationCallbacks* allocator) {
			journal.push_back("before");
			CHECK(ctx.Swapchain() != nullptr);
			CHECK(swapchain == reinterpret_cast<VkSwapchainKHR>(0x2001)); // the fake driver's swapchain handle
			CHECK(allocator == nullptr);
		});
		hooks.After<&D::DestroySwapchainKHR>([&journal](const vlay::ObserveContext& ctx, VkDevice, VkSwapchainKHR,
														const VkAllocationCallbacks* allocator) {
			journal.push_back("after");
			CHECK(ctx.Swapchain() != nullptr);
			CHECK(allocator == nullptr);
		});
	}));
	const auto registry = InstallList(std::move(list));
	FakeChain chain(driver);
	const VkDevice device = chain.CreateDevice(chain.CreateInstance());
	FakeChain::CreateSwapchain(device, VK_IMAGE_USAGE_TRANSFER_DST_BIT);
	FakeChain::DestroyDevice(device);
	CHECK(journal == std::vector<std::string>{"before", "after"});
	// The teardown never forwards a swapchain destroy for the leaked handle: the driver sees only the device destroy.
	CHECK(std::find(driver.calls.begin(), driver.calls.end(), std::string("vkDestroySwapchainKHR")) ==
		  driver.calls.end());
}

TEST_CASE("core-observable call: a throwing observer is isolated and the call still forwards once", "[unit][ci][vlay]")
{
	FakeDriver driver;
	std::vector<std::string> journal;
	std::vector<std::unique_ptr<vlay::IVulkanAdapter>> list;
	list.push_back(Adapter("thrower", [](vlay::HookSet& hooks) {
		hooks.Before<&D::CreateSwapchainKHR>([](auto&&...) { throw std::runtime_error("observer failure"); });
	}));
	list.push_back(Adapter("recorder", [&journal](vlay::HookSet& hooks) {
		hooks.After<&D::CreateSwapchainKHR>([&journal](const vlay::ObserveContext&, VkResult result, auto&&...) {
			journal.push_back("after:" + std::to_string((int)result));
		});
	}));
	const auto registry = InstallList(std::move(list));
	FakeChain chain(driver);
	const VkDevice device = chain.CreateDevice(chain.CreateInstance());
	const VkSwapchainKHR swapchain = FakeChain::CreateSwapchain(device, VK_IMAGE_USAGE_TRANSFER_DST_BIT);
	CHECK(swapchain == driver.swapchain);
	CHECK(journal == std::vector<std::string>{"after:0"});
	FakeChain::DestroySwapchain(device, swapchain);
	FakeChain::DestroyDevice(device);
}

TEST_CASE("observers of vkFreeCommandBuffers run before in reverse registration order", "[unit][ci][vlay]")
{
	ResetDownstream();
	FakeDriver driver;
	ExposeObserveCommands(driver);
	std::vector<std::string> journal;
	std::vector<std::unique_ptr<vlay::IVulkanAdapter>> list;
	for (const char* name : {"first", "second"}) {
		const std::string label = name;
		list.push_back(Adapter(label, [&journal, label](vlay::HookSet& hooks) {
			hooks.Before<&D::FreeCommandBuffers>(
				[&journal, label](const vlay::ObserveContext&, VkDevice, VkCommandPool, uint32_t,
								  const VkCommandBuffer*) { journal.push_back("before:" + label); });
		}));
	}
	const auto registry = InstallList(std::move(list));
	FakeChain chain(driver);
	const VkDevice device = chain.CreateDevice(chain.CreateInstance());
	const VkCommandBuffer buffer = AllocateOne(device);
	Resolve<PFN_vkFreeCommandBuffers>(vlay::GetDeviceProcAddr(device, "vkFreeCommandBuffers"))(device, VK_NULL_HANDLE,
																							   1, &buffer);
	CHECK(gDown.freeBuffers == 1);
	CHECK(journal == std::vector<std::string>{"before:second", "before:first"});
}

namespace {
/// Bespoke teardown hooks and generic destroy observers on one adapter, journaling one shared order.
class TeardownAdapter : public vlay::IVulkanAdapter
{
public:
	/// Journal the hooks append to (outlives the adapter, which the test owns).
	explicit TeardownAdapter(std::vector<std::string>& journal)
		: journal_(journal)
	{}
	[[nodiscard]] std::string Name() const override { return "teardown"; }
	void Subscribe(vlay::HookSet& hooks) override
	{
		hooks.Subscribe<&vlay::IVulkanAdapter::LifecycleSwapchainDestroying>();
		hooks.Subscribe<&vlay::IVulkanAdapter::LifecycleDeviceDestroying>();
		hooks.Before<&D::DestroySwapchainKHR>(
			[this](const vlay::ObserveContext&, VkDevice, VkSwapchainKHR, auto&&...) { journal_.push_back("before"); });
		hooks.After<&D::DestroySwapchainKHR>(
			[this](const vlay::ObserveContext&, VkDevice, VkSwapchainKHR, auto&&...) { journal_.push_back("after"); });
	}
	void LifecycleSwapchainDestroying(const vlay::DeviceContext&, const vlay::SwapchainContext&) override
	{
		journal_.push_back("swapchain-destroying");
	}
	void LifecycleDeviceDestroying(const vlay::DeviceContext&) override { journal_.push_back("device-destroying"); }
private:
	/// Shared journal of the test.
	std::vector<std::string>& journal_;
};

/// Adds a color attachment usage at swapchain creation and records what each observer sees of the create.
class EditingAdapter : public vlay::IVulkanAdapter
{
public:
	[[nodiscard]] std::string Name() const override { return "editor"; }
	void Subscribe(vlay::HookSet& hooks) override
	{
		hooks.Subscribe<&vlay::IVulkanAdapter::MutateSwapchainCreateInfo>();
		hooks.Before<&D::CreateSwapchainKHR>([this](const vlay::ObserveContext&, VkDevice,
													const VkSwapchainCreateInfoKHR* info,
													auto&&...) { seenBefore = info->imageUsage; });
		hooks.After<&D::CreateSwapchainKHR>([this](const vlay::ObserveContext& ctx, VkResult, VkDevice,
												   const VkSwapchainCreateInfoKHR* info, auto&&...) {
			seenAppAfter = info->imageUsage;
			if (const vlay::SwapchainContext* swapchain = ctx.Swapchain(); swapchain != nullptr) {
				seenEffectiveAfter = swapchain->imageUsage;
			}
		});
	}
	void MutateSwapchainCreateInfo(const vlay::DeviceContext&, vlay::SwapchainCreateEdit& edit) override
	{
		edit.AddUsage(VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
	}
	/// Usage the application asked for, as the observers saw it before the edit.
	VkImageUsageFlags seenBefore = 0;
	/// Usage in the application's create info as the After observer saw it (must not show the edit).
	VkImageUsageFlags seenAppAfter = 0;
	/// Effective usage the After observer saw in the swapchain facet (shows the edit).
	VkImageUsageFlags seenEffectiveAfter = 0;
};
} // namespace

TEST_CASE("core-observable create: Before and After see the application's info, After's facet the edited usage",
		  "[unit][ci][vlay]")
{
	FakeDriver driver;
	auto editor = std::make_unique<EditingAdapter>();
	EditingAdapter& seen = *editor;
	std::vector<std::unique_ptr<vlay::IVulkanAdapter>> list;
	list.push_back(std::move(editor));
	const auto registry = InstallList(std::move(list));
	FakeChain chain(driver);
	const VkDevice device = chain.CreateDevice(chain.CreateInstance());
	const VkSwapchainKHR swapchain = FakeChain::CreateSwapchain(device, VK_IMAGE_USAGE_TRANSFER_DST_BIT);
	CHECK(seen.seenBefore == VK_IMAGE_USAGE_TRANSFER_DST_BIT);
	CHECK(seen.seenAppAfter == VK_IMAGE_USAGE_TRANSFER_DST_BIT);
	CHECK(seen.seenEffectiveAfter == (VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT));
	CHECK(driver.createdUsage == seen.seenEffectiveAfter);
	FakeChain::DestroySwapchain(device, swapchain);
	FakeChain::DestroyDevice(device);
}

TEST_CASE("core-observable teardown: bespoke destroying, then observers, and a leaked swapchain before its device",
		  "[unit][ci][vlay]")
{
	FakeDriver driver;
	std::vector<std::string> journal;
	std::vector<std::unique_ptr<vlay::IVulkanAdapter>> list;
	list.push_back(std::make_unique<TeardownAdapter>(journal));
	const auto registry = InstallList(std::move(list));
	FakeChain chain(driver);
	const VkDevice device = chain.CreateDevice(chain.CreateInstance());

	const VkSwapchainKHR swapchain = FakeChain::CreateSwapchain(device, VK_IMAGE_USAGE_TRANSFER_DST_BIT);
	FakeChain::DestroySwapchain(device, swapchain);
	// Bespoke destroying runs first (the record order of the frame channel depends on it), then observers.
	CHECK(journal == std::vector<std::string>{"swapchain-destroying", "before", "after"});

	journal.clear();
	driver.calls.clear();
	FakeChain::CreateSwapchain(device, VK_IMAGE_USAGE_TRANSFER_DST_BIT);
	FakeChain::DestroyDevice(device);
	// A leaked swapchain gets the same pair (synthetic destroy) after its bespoke hook and before
	// LifecycleDeviceDestroying.
	CHECK(journal == std::vector<std::string>{"swapchain-destroying", "before", "after", "device-destroying"});
	CHECK(std::find(driver.calls.begin(), driver.calls.end(), std::string("vkDestroySwapchainKHR")) ==
		  driver.calls.end());
}

TEST_CASE("a generic present observer alone enables queue and swapchain identity", "[unit][ci][vlay]")
{
	FakeDriver driver;
	std::vector<std::unique_ptr<vlay::IVulkanAdapter>> list;
	list.push_back(
		Adapter("presenter", [](vlay::HookSet& hooks) { hooks.Before<&D::QueuePresentKHR>([](auto&&...) {}); }));
	const auto registry = InstallList(std::move(list));
	FakeChain chain(driver);
	const VkDevice device = chain.CreateDevice(chain.CreateInstance());
	// The core rows the present needs for queue and swapchain identity are served with no bespoke hook subscribed.
	for (const char* name :
		 {"vkGetDeviceQueue", "vkCreateSwapchainKHR", "vkDestroySwapchainKHR", "vkQueuePresentKHR"}) {
		CHECK(vlay::GetDeviceProcAddr(device, name) != nullptr);
	}
	const VkQueue queue = FakeChain::GetQueue(device, 0);
	const VkSwapchainKHR swapchain = FakeChain::CreateSwapchain(device, VK_IMAGE_USAGE_TRANSFER_DST_BIT);
	CHECK(FakeChain::Present(device, queue, swapchain) == VK_SUBOPTIMAL_KHR);
	FakeChain::DestroySwapchain(device, swapchain);
	FakeChain::DestroyDevice(device);
}

TEST_CASE("present-shaped After observers see the present facet and run in reverse registration order",
		  "[unit][ci][vlay]")
{
	FakeDriver driver;
	std::vector<std::string> journal;
	std::vector<std::unique_ptr<vlay::IVulkanAdapter>> list;
	for (const char* name : {"first", "second"}) {
		const std::string label = name;
		list.push_back(Adapter(label, [&journal, label](vlay::HookSet& hooks) {
			hooks.After<&D::QueuePresentKHR>([&journal, label](const vlay::ObserveContext& ctx, VkResult, auto&&...) {
				journal.push_back("after:" + label + (ctx.Present() != nullptr ? ":facet" : ":none"));
			});
		}));
	}
	const auto registry = InstallList(std::move(list));
	FakeChain chain(driver);
	const VkDevice device = chain.CreateDevice(chain.CreateInstance());
	const VkQueue queue = FakeChain::GetQueue(device, 0);
	const VkSwapchainKHR swapchain = FakeChain::CreateSwapchain(device, VK_IMAGE_USAGE_TRANSFER_DST_BIT);
	CHECK(FakeChain::Present(device, queue, swapchain) == VK_SUBOPTIMAL_KHR);
	CHECK(journal == std::vector<std::string>{"after:second:facet", "after:first:facet"});
	FakeChain::DestroySwapchain(device, swapchain);
	FakeChain::DestroyDevice(device);
}

TEST_CASE("observe and record rules are enforced at compile time", "[unit][ci][vlay]")
{
	// The static_asserts above are the check; reaching here means every rule held when the file compiled.
	SUCCEED("compile-time rules hold");
}

TEST_CASE("instrument handlers land once through dispatch and are not seen by "
		  "other observers",
		  "[unit][ci][vlay]")
{
	ResetDownstream();
	FakeDriver driver;
	ExposeObserveCommands(driver);
	std::atomic<int> plainDraws{0};
	std::atomic<int> recordedBefore{0};
	std::atomic<int> recordedAfter{0};
	std::vector<std::unique_ptr<vlay::IVulkanAdapter>> list;
	list.push_back(Adapter("plain", [&plainDraws](vlay::HookSet& hooks) {
		hooks.After<&D::CmdDraw>([&plainDraws](const vlay::ObserveContext&, VkCommandBuffer, uint32_t, uint32_t,
											   uint32_t, uint32_t) { ++plainDraws; });
	}));
	list.push_back(Adapter("recorder", [&recordedBefore, &recordedAfter](vlay::HookSet& hooks) {
		hooks.InstrumentBefore<&D::CmdDraw>([&recordedBefore](const vlay::InstrumentContext& ctx, VkCommandBuffer,
															  uint32_t, uint32_t, uint32_t, uint32_t) {
			++recordedBefore;
			ctx.Insert<&D::CmdWriteTimestamp>(VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_NULL_HANDLE, 0u);
		});
		hooks.InstrumentAfter<&D::CmdDraw>([&recordedAfter](const vlay::InstrumentContext& ctx, VkCommandBuffer,
															uint32_t, uint32_t, uint32_t, uint32_t) {
			++recordedAfter;
			const VkDebugUtilsLabelEXT label{.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT, .pLabelName = "after"};
			ctx.Insert<&D::CmdInsertDebugUtilsLabelEXT>(&label);
		});
	}));
	auto registry = InstallList(std::move(list));
	FakeChain chain(driver);
	const VkDevice device = chain.CreateDevice(chain.CreateInstance());
	const VkCommandBuffer buffer = AllocateOne(device);
	const auto draw = Resolve<PFN_vkCmdDraw>(vlay::GetDeviceProcAddr(device, "vkCmdDraw"));
	REQUIRE(draw != nullptr);
	draw(buffer, 6, 1, 0, 0);

	// The application's draw reached the driver once; each instrument handler's
	// insert reached it once, into the observed buffer.
	CHECK(gDown.draw == 1);
	CHECK(gDown.lastDrawVertices == 6);
	CHECK(gDown.timestamp == 1);
	CHECK(gDown.insertLabel == 1);
	CHECK(gDown.lastTimestampBuffer.load() == buffer);
	CHECK(gDown.lastLabelBuffer.load() == buffer);
	CHECK(recordedBefore == 1);
	CHECK(recordedAfter == 1);
	// Inserts go through dispatch, so the detour did not see them: the plain
	// observer saw only the application's call.
	CHECK(plainDraws == 1);
}

TEST_CASE("a throwing instrument handler is isolated and the call is still "
		  "forwarded once",
		  "[unit][ci][vlay]")
{
	ResetDownstream();
	FakeDriver driver;
	ExposeObserveCommands(driver);
	std::atomic<int> witness{0};
	std::vector<std::unique_ptr<vlay::IVulkanAdapter>> list;
	list.push_back(Adapter("thrower", [](vlay::HookSet& hooks) {
		hooks.InstrumentBefore<&D::CmdDraw>([](const vlay::InstrumentContext& ctx, VkCommandBuffer, uint32_t, uint32_t,
											   uint32_t, uint32_t) {
			const VkDebugUtilsLabelEXT label{.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT, .pLabelName = "before"};
			ctx.Insert<&D::CmdInsertDebugUtilsLabelEXT>(&label);
			throw std::runtime_error("instrument boom");
		});
	}));
	list.push_back(Adapter("witness", [&witness](vlay::HookSet& hooks) {
		hooks.Before<&D::CmdDraw>([&witness](const vlay::ObserveContext&, VkCommandBuffer, uint32_t, uint32_t, uint32_t,
											 uint32_t) { ++witness; });
	}));
	auto registry = InstallList(std::move(list));
	FakeChain chain(driver);
	const VkDevice device = chain.CreateDevice(chain.CreateInstance());
	const VkCommandBuffer buffer = AllocateOne(device);
	const auto draw = Resolve<PFN_vkCmdDraw>(vlay::GetDeviceProcAddr(device, "vkCmdDraw"));
	REQUIRE(draw != nullptr);
	draw(buffer, 6, 1, 0, 0);

	CHECK(witness == 1);
	// The thrower's label landed before it threw; the application's draw was
	// forwarded once, last.
	CHECK(gDown.insertLabel == 1);
	CHECK(gDown.draw == 1);
	CHECK(gDown.lastDrawVertices == 6);
	CHECK(registry->ExceptionCount(0, vlay::ObserveKeyOf<&D::CmdDraw, vlay::ObserveTiming::Before>()) == 1);
	CHECK(registry->ExceptionCount(1, vlay::ObserveKeyOf<&D::CmdDraw, vlay::ObserveTiming::Before>()) == 0);
}

TEST_CASE("a plain and an instrument subscription to one command and timing "
		  "collide; other timings do not",
		  "[unit][ci][vlay]")
{
	std::vector<std::unique_ptr<vlay::IVulkanAdapter>> list;
	list.push_back(Adapter("mixed", [](vlay::HookSet& hooks) {
		hooks.Before<&D::CmdDraw>(
			[](const vlay::ObserveContext&, VkCommandBuffer, uint32_t, uint32_t, uint32_t, uint32_t) {});
		hooks.InstrumentBefore<&D::CmdDraw>(
			[](const vlay::InstrumentContext&, VkCommandBuffer, uint32_t, uint32_t, uint32_t, uint32_t) {});
	}));
	list.push_back(Adapter("split", [](vlay::HookSet& hooks) {
		hooks.Before<&D::CmdDraw>(
			[](const vlay::ObserveContext&, VkCommandBuffer, uint32_t, uint32_t, uint32_t, uint32_t) {});
		hooks.InstrumentAfter<&D::CmdDraw>(
			[](const vlay::InstrumentContext&, VkCommandBuffer, uint32_t, uint32_t, uint32_t, uint32_t) {});
	}));
	const vlay::AdapterRegistry registry(std::move(list));
	// The colliding adapter is dropped whole (as a repeated plain subscription
	// is); the split one keeps its two hooks.
	CHECK(registry.AdapterCount() == 2);
	CHECK(registry.ExceptionCount(0, nullptr) == 1);
	CHECK(registry.ExceptionCount(1, nullptr) == 0);
	CHECK(registry.IsSubscribed(vlay::ObserveKeyOf<&D::CmdDraw, vlay::ObserveTiming::Before>()));
	CHECK(registry.IsSubscribed(vlay::ObserveKeyOf<&D::CmdDraw, vlay::ObserveTiming::After>()));
	const std::span<const vlay::InterceptRow> rows = registry.ObserveRows();
	REQUIRE(rows.size() == 1);
	CHECK(std::string(rows[0].name) == "vkCmdDraw");
}

TEST_CASE("plain and instrument handlers of one command share one registration order", "[unit][ci][vlay]")
{
	ResetDownstream();
	FakeDriver driver;
	ExposeObserveCommands(driver);
	std::vector<std::string> journal;
	std::vector<std::unique_ptr<vlay::IVulkanAdapter>> list;
	list.push_back(Adapter("p1", [&journal](vlay::HookSet& hooks) {
		hooks.Before<&D::CmdDraw>([&journal](const vlay::ObserveContext&, VkCommandBuffer, uint32_t, uint32_t, uint32_t,
											 uint32_t) { journal.push_back("before:p1"); });
	}));
	list.push_back(Adapter("r1", [&journal](vlay::HookSet& hooks) {
		hooks.InstrumentBefore<&D::CmdDraw>([&journal](const vlay::InstrumentContext&, VkCommandBuffer, uint32_t,
													   uint32_t, uint32_t,
													   uint32_t) { journal.push_back("before:r1"); });
		hooks.InstrumentAfter<&D::CmdDraw>([&journal](const vlay::InstrumentContext&, VkCommandBuffer, uint32_t,
													  uint32_t, uint32_t, uint32_t) { journal.push_back("after:r1"); });
	}));
	list.push_back(Adapter("p2", [&journal](vlay::HookSet& hooks) {
		hooks.Before<&D::CmdDraw>([&journal](const vlay::ObserveContext&, VkCommandBuffer, uint32_t, uint32_t, uint32_t,
											 uint32_t) { journal.push_back("before:p2"); });
		hooks.After<&D::CmdDraw>([&journal](const vlay::ObserveContext&, VkCommandBuffer, uint32_t, uint32_t, uint32_t,
											uint32_t) { journal.push_back("after:p2"); });
	}));
	auto registry = InstallList(std::move(list));
	FakeChain chain(driver);
	const VkDevice device = chain.CreateDevice(chain.CreateInstance());
	const VkCommandBuffer buffer = AllocateOne(device);

	const auto draw = Resolve<PFN_vkCmdDraw>(vlay::GetDeviceProcAddr(device, "vkCmdDraw"));
	REQUIRE(draw != nullptr);
	draw(buffer, 1, 1, 0, 0);
	// Before runs in registration order and After in reverse, whatever the kind
	// of each handler.
	CHECK(journal == std::vector<std::string>{"before:p1", "before:r1", "before:p2", "after:p2", "after:r1"});
}

TEST_CASE("instrument context: CommandBuffer is the observed buffer, and a "
		  "null entry point is skipped",
		  "[unit][ci][vlay]")
{
	ResetDownstream();
	FakeDriver driver;
	ExposeObserveCommands(driver);
	// The driver does not expose vkCmdWriteTimestamp, so its device table entry
	// is null.
	driver.extraDeviceCommands.erase("vkCmdWriteTimestamp");
	std::atomic<bool> sawBuffer{false};
	std::vector<std::unique_ptr<vlay::IVulkanAdapter>> list;
	list.push_back(Adapter("recorder", [&sawBuffer](vlay::HookSet& hooks) {
		hooks.InstrumentBefore<&D::CmdDraw>([&sawBuffer](const vlay::InstrumentContext& ctx, VkCommandBuffer buffer,
														 uint32_t, uint32_t, uint32_t, uint32_t) {
			sawBuffer = ctx.CommandBuffer() == buffer;
			ctx.Insert<&D::CmdWriteTimestamp>(VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_NULL_HANDLE, 0u);
		});
	}));
	auto registry = InstallList(std::move(list));
	FakeChain chain(driver);
	const VkDevice device = chain.CreateDevice(chain.CreateInstance());
	const VkCommandBuffer buffer = AllocateOne(device);
	const auto draw = Resolve<PFN_vkCmdDraw>(vlay::GetDeviceProcAddr(device, "vkCmdDraw"));
	REQUIRE(draw != nullptr);
	draw(buffer, 6, 1, 0, 0);

	CHECK(sawBuffer);
	// The null entry point is skipped: nothing is recorded, and the application's
	// draw is still forwarded once.
	CHECK(gDown.timestamp == 0);
	CHECK(gDown.draw == 1);
}

TEST_CASE("instrument handlers stay correct when many threads observe at once", "[unit][ci][vlay]")
{
	ResetDownstream();
	FakeDriver driver;
	ExposeObserveCommands(driver);
	std::atomic<int> recorded{0};
	std::vector<std::unique_ptr<vlay::IVulkanAdapter>> list;
	list.push_back(Adapter("recorder", [&recorded](vlay::HookSet& hooks) {
		hooks.InstrumentAfter<&D::CmdDraw>(
			[&recorded](const vlay::InstrumentContext& ctx, VkCommandBuffer, uint32_t, uint32_t, uint32_t, uint32_t) {
				ctx.Insert<&D::CmdWriteTimestamp>(VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_NULL_HANDLE, 0u);
				++recorded;
			});
	}));
	auto registry = InstallList(std::move(list));
	FakeChain chain(driver);
	const VkDevice device = chain.CreateDevice(chain.CreateInstance());
	const VkCommandBuffer buffer = AllocateOne(device);
	const auto draw = Resolve<PFN_vkCmdDraw>(vlay::GetDeviceProcAddr(device, "vkCmdDraw"));

	constexpr int kThreads = 4;
	constexpr int kCallsPerThread = 2000;
	std::vector<std::thread> threads;
	for (int t = 0; t < kThreads; ++t) {
		threads.emplace_back([&] {
			for (int i = 0; i < kCallsPerThread; ++i) {
				draw(buffer, 1, 1, 0, 0);
			}
		});
	}
	for (std::thread& thread : threads) {
		thread.join();
	}
	CHECK(recorded == kThreads * kCallsPerThread);
	// Each application draw reached the driver once, and each recorded timestamp
	// once.
	CHECK(gDown.draw == kThreads * kCallsPerThread);
	CHECK(gDown.timestamp == kThreads * kCallsPerThread);
}

namespace {
/// Fake vkGetSwapchainImagesKHR whose data call is incomplete: it writes two of
/// the three images and returns VK_INCOMPLETE with the count it wrote.
VKAPI_ATTR VkResult VKAPI_CALL FakeImagesIncomplete(VkDevice, VkSwapchainKHR, uint32_t* pCount, VkImage* pImages)
{
	if (pImages == nullptr) {
		*pCount = 3;
		return VK_SUCCESS;
	}
	pImages[0] = reinterpret_cast<VkImage>(uintptr_t{0x1001});
	pImages[1] = reinterpret_cast<VkImage>(uintptr_t{0x1002});
	*pCount = 2;
	return VK_INCOMPLETE;
}

/// Fake vkGetSwapchainImagesKHR whose data call fails.
VKAPI_ATTR VkResult VKAPI_CALL FakeImagesFail(VkDevice, VkSwapchainKHR, uint32_t* pCount, VkImage* pImages)
{
	if (pImages == nullptr) {
		*pCount = 3;
		return VK_SUCCESS;
	}
	return VK_ERROR_OUT_OF_HOST_MEMORY;
}

/// Observe adapter that records the surface identity seen at swapchain create
/// and destroy (Before and After).
struct IdentityLog
{
	/// SurfaceOf at create After, for the swapchain the facet names.
	std::vector<std::optional<vlay::SurfaceId>> created;
	/// Whether SurfaceOf found the swapchain at destroy Before.
	std::vector<bool> foundAtDestroyBefore;
	/// Whether SurfaceOf found the swapchain at destroy After.
	std::vector<bool> foundAtDestroyAfter;
	/// Surface id the destroy facet carried at destroy Before.
	std::vector<vlay::SurfaceId> facetAtDestroy;
};
} // namespace

TEST_CASE("queries: allowlisted commands answer through the layer's downstream table", "[unit][ci][vlay]")
{
	FakeDriver driver;
	std::vector<std::unique_ptr<vlay::IVulkanAdapter>> list;
	list.push_back(Adapter("idle", [](vlay::HookSet&) {}));
	auto registry = InstallList(std::move(list));
	FakeChain chain(driver);
	const VkDevice device = chain.CreateDevice(chain.CreateInstance());
	const std::shared_ptr<const vlay::DeviceContext> context = vlay::FindDeviceContext(device);
	REQUIRE(context != nullptr);
	const vlay::ObserveContext ctx(*context);

	// Swapchain images: the driver's three, enumerated with the count-then-fill
	// idiom.
	const VkSwapchainKHR swapchain = FakeChain::CreateSwapchain(device, VK_IMAGE_USAGE_TRANSFER_DST_BIT);
	const auto images = ctx.Enumerate<&D::GetSwapchainImagesKHR>(device, swapchain);
	REQUIRE(images.has_value());
	CHECK(*images == std::vector<VkImage>(driver.images.begin(), driver.images.end()));
	// A value-returning query returns the command's result.
	uint32_t count = 0;
	const auto status = ctx.Query<&D::GetSwapchainImagesKHR>(device, swapchain, &count, nullptr);
	REQUIRE(status.has_value());
	CHECK(*status == VK_SUCCESS);
	CHECK(count == 3);

	// Physical device: a void query reports true when it ran and writes its
	// output.
	VkPhysicalDeviceProperties properties{};
	CHECK(ctx.Query<&VkuInstanceDispatchTable::GetPhysicalDeviceProperties>(ctx.PhysicalDevice(), &properties));
	CHECK(std::string(properties.deviceName) == "Fake GPU");
	// Queue families: the two the fake reports, in driver order.
	const auto families =
		ctx.Enumerate<&VkuInstanceDispatchTable::GetPhysicalDeviceQueueFamilyProperties>(ctx.PhysicalDevice());
	REQUIRE(families.has_value());
	REQUIRE(families->size() == 2);
	CHECK((*families)[0].queueFlags == VK_QUEUE_TRANSFER_BIT);
	CHECK((*families)[1].queueFlags == (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT));
	// The fake does not expose vkGetPhysicalDeviceMemoryProperties: its entry
	// point is missing, so the void query reports false and writes nothing.
	VkPhysicalDeviceMemoryProperties memory{};
	CHECK_FALSE(ctx.Query<&VkuInstanceDispatchTable::GetPhysicalDeviceMemoryProperties>(ctx.PhysicalDevice(), &memory));
	FakeChain::DestroySwapchain(device, swapchain);
	FakeChain::DestroyDevice(device);
}

TEST_CASE("queries answer nothing when the entry point or the instance is missing", "[unit][ci][vlay]")
{
	// A bare context: no downstream device table and no instance.
	const vlay::DeviceContext bare{};
	const vlay::ObserveContext ctx(bare);
	uint32_t count = 0;
	VkPhysicalDeviceProperties properties{};
	CHECK_FALSE(ctx.Query<&VkuInstanceDispatchTable::GetPhysicalDeviceProperties>(VK_NULL_HANDLE, &properties));
	CHECK_FALSE(ctx.Query<&D::GetSwapchainImagesKHR>(VK_NULL_HANDLE, VK_NULL_HANDLE, &count, nullptr).has_value());
	CHECK_FALSE(ctx.Enumerate<&D::GetSwapchainImagesKHR>(VK_NULL_HANDLE, VK_NULL_HANDLE).has_value());
}

TEST_CASE("enumeration: a VK_INCOMPLETE data call keeps the items it wrote; a "
		  "failed data call gives nothing",
		  "[unit][ci][vlay]")
{
	{
		FakeDriver driver;
		driver.extraDeviceCommands["vkGetSwapchainImagesKHR"] =
			reinterpret_cast<PFN_vkVoidFunction>(FakeImagesIncomplete);
		std::vector<std::unique_ptr<vlay::IVulkanAdapter>> list;
		list.push_back(Adapter("idle", [](vlay::HookSet&) {}));
		auto registry = InstallList(std::move(list));
		FakeChain chain(driver);
		const VkDevice device = chain.CreateDevice(chain.CreateInstance());
		const std::shared_ptr<const vlay::DeviceContext> context = vlay::FindDeviceContext(device);
		REQUIRE(context != nullptr);
		const vlay::ObserveContext ctx(*context);
		const auto images = ctx.Enumerate<&D::GetSwapchainImagesKHR>(device, VK_NULL_HANDLE);
		REQUIRE(images.has_value());
		CHECK(images->size() == 2);
		FakeChain::DestroyDevice(device);
	}
	{
		FakeDriver driver;
		driver.extraDeviceCommands["vkGetSwapchainImagesKHR"] = reinterpret_cast<PFN_vkVoidFunction>(FakeImagesFail);
		std::vector<std::unique_ptr<vlay::IVulkanAdapter>> list;
		list.push_back(Adapter("idle", [](vlay::HookSet&) {}));
		auto registry = InstallList(std::move(list));
		FakeChain chain(driver);
		const VkDevice device = chain.CreateDevice(chain.CreateInstance());
		const std::shared_ptr<const vlay::DeviceContext> context = vlay::FindDeviceContext(device);
		REQUIRE(context != nullptr);
		const vlay::ObserveContext ctx(*context);
		CHECK_FALSE(ctx.Enumerate<&D::GetSwapchainImagesKHR>(device, VK_NULL_HANDLE).has_value());
		FakeChain::DestroyDevice(device);
	}
}

TEST_CASE("surface identity: a created swapchain has one, a destroyed one "
		  "loses it, a reused handle gets a new one",
		  "[unit][ci][vlay]")
{
	FakeDriver driver;
	IdentityLog log;
	std::vector<std::unique_ptr<vlay::IVulkanAdapter>> list;
	list.push_back(Adapter("identity", [&log](vlay::HookSet& hooks) {
		hooks.After<&D::CreateSwapchainKHR>([&log](const vlay::ObserveContext& ctx, VkResult, VkDevice, auto&&...) {
			const vlay::SwapchainContext* swapchain = ctx.Swapchain();
			log.created.push_back(swapchain != nullptr ? ctx.SurfaceOf(swapchain->swapchain) : std::nullopt);
		});
		hooks.Before<&D::DestroySwapchainKHR>(
			[&log](const vlay::ObserveContext& ctx, VkDevice, VkSwapchainKHR swapchain, auto&&...) {
				log.foundAtDestroyBefore.push_back(ctx.SurfaceOf(swapchain).has_value());
				const vlay::SwapchainContext* facet = ctx.Swapchain();
				log.facetAtDestroy.push_back(facet != nullptr ? facet->surfaceId : 0);
			});
		hooks.After<&D::DestroySwapchainKHR>(
			[&log](const vlay::ObserveContext& ctx, VkDevice, VkSwapchainKHR swapchain, auto&&...) {
				log.foundAtDestroyAfter.push_back(ctx.SurfaceOf(swapchain).has_value());
			});
	}));
	auto registry = InstallList(std::move(list));
	FakeChain chain(driver);
	const VkDevice device = chain.CreateDevice(chain.CreateInstance());

	const VkSwapchainKHR first = FakeChain::CreateSwapchain(device, VK_IMAGE_USAGE_TRANSFER_DST_BIT);
	REQUIRE(log.created.size() == 1);
	REQUIRE(log.created[0].has_value());
	// The identity is assigned before the After handlers run.
	const vlay::SurfaceId firstSurface = *log.created[0];

	FakeChain::DestroySwapchain(device, first);
	REQUIRE(log.foundAtDestroyBefore.size() == 1);
	// The core removes the swapchain before the Before handlers run, so SurfaceOf
	// finds nothing there (the facet has the identity), and nothing at After
	// either.
	CHECK_FALSE(log.foundAtDestroyBefore[0]);
	CHECK(log.facetAtDestroy[0] == firstSurface);
	REQUIRE(log.foundAtDestroyAfter.size() == 1);
	CHECK_FALSE(log.foundAtDestroyAfter[0]);

	// The fake driver hands out the same handle again: the new swapchain gets a
	// new identity.
	const VkSwapchainKHR second = FakeChain::CreateSwapchain(device, VK_IMAGE_USAGE_TRANSFER_DST_BIT);
	CHECK(second == first);
	REQUIRE(log.created.size() == 2);
	REQUIRE(log.created[1].has_value());
	CHECK(*log.created[1] != firstSurface);

	// Untracked handles find nothing: the null handle, and a handle the core
	// never saw.
	const vlay::DeviceContext bare{};
	const vlay::ObserveContext ctx(bare);
	CHECK_FALSE(ctx.SurfaceOf(VK_NULL_HANDLE).has_value());
	CHECK_FALSE(ctx.SurfaceOf(reinterpret_cast<VkSwapchainKHR>(uintptr_t{0x9999})).has_value());

	FakeChain::DestroySwapchain(device, second);
	FakeChain::DestroyDevice(device);
}
