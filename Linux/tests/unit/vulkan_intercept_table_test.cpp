// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <VulkanLayerCore/AdapterRegistry.h>
#include <VulkanLayerCore/HookSet.h>
#include <VulkanLayerCore/IVulkanAdapter.h>
#include <VulkanLayerCore/InterceptTable.h>
#include <VulkanLayerCore/LayerLookup.h>

#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <set>
#include <span>
#include <string>
#include <vector>

namespace vlay = pmon::lin::vlay;

namespace {
/// Adapter that observes vkQueueSubmit before it runs, so the registry owns an observe row for it.
class SubmitObserverAdapter : public vlay::IVulkanAdapter
{
public:
	/// Name() reported to the registry.
	[[nodiscard]] std::string Name() const override { return "submit-observer"; }
	void Subscribe(vlay::HookSet& hooks) override
	{
		hooks.Before<&VkuDeviceDispatchTable::QueueSubmit>(
			[](const vlay::ObserveContext&, VkQueue, uint32_t, const VkSubmitInfo*, VkFence) {});
	}
};
} // namespace

TEST_CASE("intercept table names are unique and core rows keep their order", "[unit][ci][vlay]")
{
	const std::span<const vlay::InterceptRow> table = vlay::GetInterceptTable();
	REQUIRE(!table.empty());
	REQUIRE(std::string(table.front().name) == "vkGetInstanceProcAddr");
	std::set<std::string> names;
	for (const vlay::InterceptRow& row : table) {
		REQUIRE(names.insert(row.name).second);
	}
}

TEST_CASE("FindInterceptRow serves core rows always, observe rows only from their registry", "[unit][ci][vlay]")
{
	const vlay::InterceptRow* core = vlay::FindInterceptRow("vkGetInstanceProcAddr", nullptr);
	REQUIRE(core != nullptr);
	REQUIRE(std::string(core->name) == "vkGetInstanceProcAddr");
	REQUIRE(!core->observe);
	REQUIRE(vlay::FindInterceptRow("vkGetInstanceProcAddr", nullptr) == core);

	REQUIRE(vlay::FindInterceptRow("vkNoSuchCommand", nullptr) == nullptr);
	REQUIRE(vlay::FindInterceptRow("vkQueueSubmit", nullptr) == nullptr);

	// The registry without observers serves no observe row for vkQueueSubmit.
	vlay::AdapterRegistry empty(std::vector<std::unique_ptr<vlay::IVulkanAdapter>>{});
	REQUIRE(vlay::FindInterceptRow("vkQueueSubmit", &empty) == nullptr);

	std::vector<std::unique_ptr<vlay::IVulkanAdapter>> adapters;
	adapters.push_back(std::make_unique<SubmitObserverAdapter>());
	vlay::AdapterRegistry observing(std::move(adapters));
	const vlay::InterceptRow* observe = vlay::FindInterceptRow("vkQueueSubmit", &observing);
	REQUIRE(observe != nullptr);
	REQUIRE(std::string(observe->name) == "vkQueueSubmit");
	REQUIRE(observe->observe);
	REQUIRE(observe->hooks.size() == 2);
	REQUIRE(observe == observing.FindObserveRow("vkQueueSubmit"));
	REQUIRE(vlay::FindInterceptRow("vkNoSuchCommand", &observing) == nullptr);

	// Core rows stay reachable through a registry that has observers.
	REQUIRE(vlay::FindInterceptRow("vkGetInstanceProcAddr", &observing) == core);
	REQUIRE(vlay::IsInterceptEnabled(*observe, &observing));
	REQUIRE(!vlay::IsInterceptEnabled(*observe, nullptr));
}

TEST_CASE("device and queue lookups answer null handles and unknown handles with null", "[unit][ci][vlay]")
{
	REQUIRE(vlay::FindDeviceContext(VK_NULL_HANDLE) == nullptr);
	REQUIRE(vlay::FindQueueDeviceContext(VK_NULL_HANDLE) == nullptr);

	// A stand-in dispatchable handle the layer never created: its dispatch slot holds no device or queue.
	void* dispatchSlot = nullptr;
	const auto fakeDevice = reinterpret_cast<VkDevice>(&dispatchSlot);
	const auto fakeQueue = reinterpret_cast<VkQueue>(&dispatchSlot);
	REQUIRE(vlay::FindDeviceContext(fakeDevice) == nullptr);
	REQUIRE(vlay::FindQueueDeviceContext(fakeQueue) == nullptr);
}
