// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <VulkanLayerCore/HookKey.h>
#include <VulkanLayerCore/IVulkanAdapter.h>
#include <VulkanLayerCore/InterceptRow.h>
#include <VulkanLayerCore/InterceptTable.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <set>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace vlay = pmon::lin::vlay;

namespace {
using F = vlay::IVulkanAdapter;

/// Class (a) is Lifecycle: full DeviceContext, may call the driver. Class (b) is Mutate: create-info or present edits.
enum class HookClass
{
	Lifecycle,
	Mutate,
};

/// One bespoke hook as the tier inventory lists it.
struct BespokeHook
{
	/// Name the hook has in describe output and in the naming convention.
	std::string name;
	/// Tier class of the hook.
	HookClass hookClass;
	/// Key the intercept table publishes for the hook.
	vlay::HookKey key;
};

/// Objects that own a core-tracked lifetime (the instance, device and swapchain rows of the slot grid).
constexpr std::array<std::string_view, 3> kObjects{"Instance", "Device", "Swapchain"};
/// Present stages that have a Mutate slot.
constexpr std::array<std::string_view, 4> kPresentStages{"TargetComplete", "Augment", "RenderAugmentation", "Composed"};

/// Explicit inventory of the bespoke hooks. A new bespoke hook fails the tests below until this list, the docs table
/// (7.8) and the describe goldens are updated on purpose.
std::vector<BespokeHook> Inventory()
{
	return {
		{"LifecycleDeviceCreated", HookClass::Lifecycle, vlay::HookKeyOf<&F::LifecycleDeviceCreated>()},
		{"LifecycleDeviceDestroying", HookClass::Lifecycle, vlay::HookKeyOf<&F::LifecycleDeviceDestroying>()},
		{"LifecycleSwapchainDestroying", HookClass::Lifecycle, vlay::HookKeyOf<&F::LifecycleSwapchainDestroying>()},
		{"MutateDeviceCreateInfo", HookClass::Mutate, vlay::HookKeyOf<&F::MutateDeviceCreateInfo>()},
		{"MutateSwapchainCreateInfo", HookClass::Mutate, vlay::HookKeyOf<&F::MutateSwapchainCreateInfo>()},
		{"MutatePresentTargetComplete", HookClass::Mutate, vlay::HookKeyOf<&F::MutatePresentTargetComplete>()},
		{"MutatePresentAugment", HookClass::Mutate, vlay::HookKeyOf<&F::MutatePresentAugment>()},
		{"MutatePresentRenderAugmentation", HookClass::Mutate, vlay::HookKeyOf<&F::MutatePresentRenderAugmentation>()},
		{"MutatePresentComposed", HookClass::Mutate, vlay::HookKeyOf<&F::MutatePresentComposed>()},
	};
}

/// Returns why `hook` breaks the naming convention, or an empty string when it follows it.
std::string NamingError(const BespokeHook& hook)
{
	const std::string_view name = hook.name;
	if (hook.hookClass == HookClass::Lifecycle) {
		if (!name.starts_with("Lifecycle")) {
			return "class (a) hook without the Lifecycle prefix";
		}
		const std::string_view rest = name.substr(std::string_view("Lifecycle").size());
		for (const std::string_view object : kObjects) {
			if (rest.starts_with(object)) {
				const std::string_view tense = rest.substr(object.size());
				return (tense == "Created" || tense == "Destroying") ? std::string{}
																	 : "lifecycle tense must be Created or Destroying";
			}
		}
		return "lifecycle object must be Instance, Device or Swapchain";
	}
	if (!name.starts_with("Mutate")) {
		return "class (b) hook without the Mutate prefix";
	}
	const std::string_view rest = name.substr(std::string_view("Mutate").size());
	if (rest.starts_with("Present")) {
		const std::string_view stage = rest.substr(std::string_view("Present").size());
		return std::find(kPresentStages.begin(), kPresentStages.end(), stage) != kPresentStages.end()
				   ? std::string{}
				   : "present stage must be one of TargetComplete, Augment, RenderAugmentation, Composed";
	}
	for (const std::string_view object : kObjects) {
		if (rest.starts_with(object)) {
			return rest.substr(object.size()) == "CreateInfo" ? std::string{} : "mutate target must be CreateInfo";
		}
	}
	return "mutate object must be Instance, Device or Swapchain, or a MutatePresent stage";
}
} // namespace

// Signatures of the bespoke hooks. Lifecycle hooks take only const references to context (they cannot edit state
// the application sees); the Mutate hooks take the edit or present object they are allowed to change.
static_assert(std::is_same_v<decltype(&F::LifecycleDeviceCreated), void (F::*)(const vlay::DeviceContext&)>);
static_assert(std::is_same_v<decltype(&F::LifecycleDeviceDestroying), void (F::*)(const vlay::DeviceContext&)>);
static_assert(std::is_same_v<decltype(&F::LifecycleSwapchainDestroying),
							 void (F::*)(const vlay::DeviceContext&, const vlay::SwapchainContext&)>);
static_assert(std::is_same_v<decltype(&F::MutateDeviceCreateInfo),
							 void (F::*)(const vlay::PhysicalDeviceContext&, vlay::DeviceCreateEdit&)>);
static_assert(std::is_same_v<decltype(&F::MutateSwapchainCreateInfo),
							 void (F::*)(const vlay::DeviceContext&, vlay::SwapchainCreateEdit&)>);
static_assert(std::is_same_v<decltype(&F::MutatePresentTargetComplete), void (F::*)(vlay::PresentContext&)>);
static_assert(std::is_same_v<decltype(&F::MutatePresentAugment), void (F::*)(vlay::PresentContext&)>);
static_assert(std::is_same_v<decltype(&F::MutatePresentRenderAugmentation),
							 bool (F::*)(const vlay::PresentContext&, const vlay::AugmentationTarget&)>);
static_assert(std::is_same_v<decltype(&F::MutatePresentComposed), void (F::*)(vlay::PresentContext&)>);

TEST_CASE("bespoke inventory has three lifecycle hooks and six mutate hooks", "[unit][ci][vlay]")
{
	const std::vector<BespokeHook> inventory = Inventory();
	CHECK(inventory.size() == 9);
	CHECK(std::count_if(inventory.begin(), inventory.end(),
						[](const BespokeHook& hook) { return hook.hookClass == HookClass::Lifecycle; }) == 3);
	CHECK(std::count_if(inventory.begin(), inventory.end(),
						[](const BespokeHook& hook) { return hook.hookClass == HookClass::Mutate; }) == 6);
	std::set<std::string> names;
	for (const BespokeHook& hook : inventory) {
		CHECK(names.insert(hook.name).second);
	}
}

TEST_CASE("the intercept table publishes exactly the bespoke inventory among its non-observe hooks", "[unit][ci][vlay]")
{
	std::set<vlay::HookKey> expected;
	for (const BespokeHook& hook : Inventory()) {
		expected.insert(hook.key);
	}

	std::set<vlay::HookKey> published;
	for (const vlay::InterceptRow& row : vlay::GetInterceptTable()) {
		for (const vlay::HookKey key : row.hooks) {
			const std::string name = key->name();
			if (!name.starts_with("Before:") && !name.starts_with("After:")) {
				published.insert(key);
			}
		}
	}
	CHECK(published == expected);
}

TEST_CASE("bespoke hook names match their inventory name and the naming convention", "[unit][ci][vlay]")
{
	for (const BespokeHook& hook : Inventory()) {
		CHECK(hook.key->name() == hook.name);
		CHECK(NamingError(hook).empty());
	}
}

TEST_CASE("naming check rejects names outside the convention", "[unit][ci][vlay]")
{
	CHECK(!NamingError({"OnDeviceCreated", HookClass::Lifecycle, nullptr}).empty());
	CHECK(!NamingError({"LifecycleDeviceCreate", HookClass::Lifecycle, nullptr}).empty());
	CHECK(!NamingError({"LifecycleQueueCreated", HookClass::Lifecycle, nullptr}).empty());
	CHECK(!NamingError({"BeforePresent", HookClass::Mutate, nullptr}).empty());
	CHECK(!NamingError({"MutatePresentStage", HookClass::Mutate, nullptr}).empty());
	CHECK(!NamingError({"EditDeviceCreate", HookClass::Mutate, nullptr}).empty());
	CHECK(NamingError({"MutatePresentComposed", HookClass::Mutate, nullptr}).empty());
}

TEST_CASE("exactly the three core-observable rows are the present and swapchain commands", "[unit][ci][vlay]")
{
	std::set<std::string> observable;
	for (const vlay::InterceptRow& row : vlay::GetInterceptTable()) {
		if (row.coreObservable) {
			observable.insert(row.name);
		}
	}
	const std::set<std::string> expected{"vkCreateSwapchainKHR", "vkDestroySwapchainKHR", "vkQueuePresentKHR"};
	CHECK(observable == expected);
}
