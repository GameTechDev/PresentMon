// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <InjectedModuleTable.h>

#include <InjectedFramework/FrameworkConfig.h>
#include <InjectedFramework/Framework.h>

#include <Ipc/ClientRuntime.h>

#include <VulkanLayerCore/HookSet.h>
#include <VulkanLayerCore/IVulkanAdapter.h>
#include <VulkanLayerCore/LayerDescribe.h>
#include <VulkanLayerCore/AdapterRegistry.h>
#include <VulkanLayerCore/ModuleRegistry.h>

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <vulkan/vulkan_core.h>

#include <cstdlib>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace vlay = pmon::lin::vlay;
namespace ifr = pmon::lin::ifr;
namespace ipc = pmon::lin::ipc;
namespace fs = std::filesystem;
using namespace std::string_literals;
using F = vlay::IVulkanAdapter;
using nlohmann::json;

namespace {
/// Adapter subscribing only the After observer of vkQueuePresentKHR (the shape of present measurement's present path).
class PresentObserverAdapter : public vlay::IVulkanAdapter
{
public:
	[[nodiscard]] std::string Name() const override { return "after"; }
	void Subscribe(vlay::HookSet& hooks) override
	{
		hooks.After<&VkuDeviceDispatchTable::QueuePresentKHR>([](const vlay::ObserveContext&, VkResult, auto&&...) {});
	}
};

/// Adapter subscribing swapchain edits and MutatePresentAugment.
class EditingAdapter : public vlay::IVulkanAdapter
{
public:
	[[nodiscard]] std::string Name() const override { return "editor"; }
	void Subscribe(vlay::HookSet& hooks) override
	{
		hooks.Subscribe<&F::MutateSwapchainCreateInfo>();
		hooks.Subscribe<&F::MutatePresentAugment>();
	}
};

/// Adapter observing vkCmdDraw after the call with a plain handler.
class DrawWatchAdapter : public vlay::IVulkanAdapter
{
public:
	[[nodiscard]] std::string Name() const override { return "watch"; }
	void Subscribe(vlay::HookSet& hooks) override
	{
		hooks.After<&VkuDeviceDispatchTable::CmdDraw>(
			[](const vlay::ObserveContext&, VkCommandBuffer, uint32_t, uint32_t, uint32_t, uint32_t) {});
	}
};

/// Adapter recording into vkCmdDraw after the call (an instrument handler on the same hook as DrawWatchAdapter).
class DrawRecorderAdapter : public vlay::IVulkanAdapter
{
public:
	[[nodiscard]] std::string Name() const override { return "recorder"; }
	void Subscribe(vlay::HookSet& hooks) override
	{
		hooks.InstrumentAfter<&VkuDeviceDispatchTable::CmdDraw>(
			[](const vlay::InstrumentContext&, VkCommandBuffer, uint32_t, uint32_t, uint32_t, uint32_t) {});
	}
};

/// Downstream device that exposes present and destroy but not swapchain creation.
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL PartialGetDeviceProcAddr(VkDevice, const char* name)
{
	static const auto kAny = reinterpret_cast<PFN_vkVoidFunction>(&PartialGetDeviceProcAddr);
	return name == "vkQueuePresentKHR"s || name == "vkDestroyDevice"s || name == "vkGetDeviceProcAddr"s ? kAny
																										: nullptr;
}

/// Downstream instance without VK_KHR_device_group_creation (core entry points only).
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL PartialGetInstanceProcAddr(VkInstance, const char* name)
{
	static const auto kAny = reinterpret_cast<PFN_vkVoidFunction>(&PartialGetInstanceProcAddr);
	return name == "vkEnumeratePhysicalDeviceGroupsKHR"s ? nullptr : kAny;
}

/// Registry built from `adapters` in registration order.
template <typename... T>
vlay::AdapterRegistry MakeRegistry(std::unique_ptr<T>... adapters)
{
	std::vector<std::unique_ptr<vlay::IVulkanAdapter>> list;
	(list.push_back(std::move(adapters)), ...);
	return vlay::AdapterRegistry(std::move(list));
}

/// Parsed describe document for `registry` (null: pass-through) and optional `device`.
json Describe(const vlay::AdapterRegistry* registry, const vlay::DeviceContext* device = nullptr)
{
	return json::parse(vlay::FormatLayerDescription(vlay::DescribeLayer(registry, device)));
}

/// Hook object `name` from a describe document.
json Hook(const json& description, const std::string& name)
{
	for (const json& hook : description.at("hooks")) {
		if (hook.at("name") == name) {
			return hook;
		}
	}
	FAIL("hook missing: " << name);
	return {};
}

/// Intercept row `name` from a describe document.
json Intercept(const json& description, const std::string& name)
{
	for (const json& row : description.at("intercepts")) {
		if (row.at("name") == name) {
			return row;
		}
	}
	FAIL("intercept row missing: " << name);
	return {};
}

/// Subscribers of hook `name` from a describe document.
std::vector<std::string> Subscribers(const json& description, const std::string& name)
{
	for (const json& hook : description.at("hooks")) {
		if (hook.at("name") == name) {
			return hook.at("subscribers").get<std::vector<std::string>>();
		}
	}
	FAIL("hook missing: " << name);
	return {};
}
} // namespace

TEST_CASE("layer describe lists instrument subscribers only where a hook has one", "[unit][ci][vlay]")
{
	SECTION("a hook with an instrument subscriber lists it in instrumenters, after its subscribers")
	{
		const auto registry =
			MakeRegistry(std::make_unique<DrawWatchAdapter>(), std::make_unique<DrawRecorderAdapter>());
		const json description = Describe(&registry);
		CHECK(Subscribers(description, "After:vkCmdDraw") == std::vector<std::string>{"watch", "recorder"});
		CHECK(Hook(description, "After:vkCmdDraw").at("instrumenters") == json::array({"recorder"}));
	}

	SECTION("a plain-only hook has no instrumenters key, so its describe shape is unchanged")
	{
		const auto registry = MakeRegistry(std::make_unique<DrawWatchAdapter>());
		const json description = Describe(&registry);
		CHECK(Subscribers(description, "After:vkCmdDraw") == std::vector<std::string>{"watch"});
		CHECK_FALSE(Hook(description, "After:vkCmdDraw").contains("instrumenters"));
	}
}

TEST_CASE("layer describe reports subscribers and resolver results", "[unit][ci][vlay]")
{
	SECTION("pass-through core: only core-required intercepts return detours")
	{
		const json description = Describe(nullptr);
		CHECK(description.at("adapters").empty());
		CHECK_FALSE(description.contains("context_id"));
		CHECK(Subscribers(description, "MutatePresentAugment").empty());
		CHECK(Intercept(description, "vkCreateDevice").at("returned") == "detour");
		CHECK(Intercept(description, "vkCreateDevice").at("core_required") == true);
		CHECK(Intercept(description, "vkQueuePresentKHR").at("returned") == "downstream");
		CHECK(Intercept(description, "vkQueuePresentKHR").at("downstream_available").is_null());
	}

	SECTION("subscriptions pull in exactly the intercepts their hooks need")
	{
		const auto registry =
			MakeRegistry(std::make_unique<PresentObserverAdapter>(), std::make_unique<EditingAdapter>());
		const json description = Describe(&registry);
		CHECK(description.at("adapters") == json::array({"after", "editor"}));
		CHECK(Subscribers(description, "After:vkQueuePresentKHR") == std::vector<std::string>{"after"});
		CHECK(Subscribers(description, "MutatePresentAugment") == std::vector<std::string>{"editor"});
		CHECK(Subscribers(description, "LifecycleDeviceCreated").empty());
		const json present = Intercept(description, "vkQueuePresentKHR");
		CHECK(present.at("subscribed") == true);
		CHECK(present.at("core_required") == false);
		CHECK(present.at("returned") == "detour");
		CHECK(Intercept(description, "vkDestroyDevice").at("subscribed") == false);
	}

	SECTION("per-device rows check downstream availability")
	{
		const auto registry = MakeRegistry(std::make_unique<PresentObserverAdapter>());
		vlay::DeviceContext device;
		device.id = 42;
		device.device = reinterpret_cast<VkDevice>(0x10);
		device.getDeviceProcAddr = PartialGetDeviceProcAddr;
		const json description = Describe(&registry, &device);
		CHECK(description.at("context_id") == 42);
		CHECK(Intercept(description, "vkQueuePresentKHR").at("downstream_available") == true);
		CHECK(Intercept(description, "vkQueuePresentKHR").at("returned") == "detour");
		const json swapchain = Intercept(description, "vkCreateSwapchainKHR");
		CHECK(swapchain.at("subscribed") == true);
		CHECK(swapchain.at("downstream_available") == false);
		CHECK(swapchain.at("returned") == "downstream");
		// Instance-level rows: the device has no instance routing here, so availability is unknown.
		CHECK(Intercept(description, "vkCreateDevice").at("downstream_available").is_null());
	}

	SECTION("instance rows check the parent instance like vkGetInstanceProcAddr does")
	{
		const auto registry = MakeRegistry(std::make_unique<PresentObserverAdapter>());
		auto instance = std::make_shared<vlay::InstanceContext>();
		instance->instance = reinterpret_cast<VkInstance>(0x30);
		instance->getInstanceProcAddr = PartialGetInstanceProcAddr;
		vlay::DeviceContext device;
		device.id = 7;
		device.device = reinterpret_cast<VkDevice>(0x10);
		device.instance = instance;
		const json description = Describe(&registry, &device);
		CHECK(Intercept(description, "vkCreateDevice").at("downstream_available") == true);
		CHECK(Intercept(description, "vkCreateDevice").at("returned") == "detour");
		const json groupsKhr = Intercept(description, "vkEnumeratePhysicalDeviceGroupsKHR");
		CHECK(groupsKhr.at("core_required") == true);
		CHECK(groupsKhr.at("downstream_available") == false);
		CHECK(groupsKhr.at("returned") == "downstream");
		// Global rows never ask downstream.
		CHECK(Intercept(description, "vkCreateInstance").at("downstream_available").is_null());
		CHECK(Intercept(description, "vkCreateInstance").at("returned") == "detour");
	}
}

namespace {
/// Describe document of the real Vulkan module table composed for PMON_MODULES=`modules`; `recorderSocket`
/// configures the inspection channel without connecting while composing.
json DescribeComposition(const std::string& modules, const bool recorderSocket = false)
{
	ifr::Framework runtime(ifr::FrameworkConfig{
		.api = ipc::GraphicsApi::Vulkan,
		.modules = ifr::ParseModuleList(modules),
		.ipc = ipc::ClientConfig{.socketSpec = recorderSocket ? "/nonexistent/pmon-describe.sock" : ""},
	});
	const vlay::AdapterRegistry registry(vlay::ComposeVulkanAdapters(runtime));
	return Describe(&registry);
}
} // namespace

namespace {
// Golden files are derived from the code and never edited by hand. A merge conflict in one of them is resolved by
// rerunning PMON_UPDATE_GOLDEN=1 on the merged tree, then reviewing the rewritten files.

/// True when PMON_UPDATE_GOLDEN=1 asks the golden tests to rewrite their files.
bool UpdateGoldens_()
{
	const char* update = std::getenv("PMON_UPDATE_GOLDEN");
	return update != nullptr && update == "1"s;
}

/// Describe document of the canonical composition: every registered module enabled, recorder socket configured.
/// The per-entry-point and per-hook goldens are read from this one composition.
json CanonicalDescribe()
{
	std::string tokens;
	for (const vlay::VulkanModuleInfo& module : vlay::RegisteredVulkanModules()) {
		tokens += (tokens.empty() ? "" : ",") + std::string(module.token);
	}
	return DescribeComposition(tokens, true);
}

/// The production compositions the composition golden covers, by name.
std::map<std::string, json> ProductionDescribes()
{
	return {
		{"present", DescribeComposition("present")},
		{"present_overlay", DescribeComposition("present,overlay")},
		{"overlay_only", DescribeComposition("overlay")},
		{"present_overlay_inspection", DescribeComposition("present,overlay,inspection", true)},
		{"inspection_without_port", DescribeComposition("present,overlay,inspection")},
		{"composed_only_port", DescribeComposition("present,inspection-composed", true)},
		{"unimplemented", DescribeComposition("present,hologram")},
	};
}

/// Entry-point goldens: row facts (scope, core requirement, the hooks that need the row), one document per row.
std::map<std::string, json> EntryPointGoldens(const json& description)
{
	std::map<std::string, json> goldens;
	for (const json& row : description.at("intercepts")) {
		const std::string name = row.at("name").get<std::string>();
		goldens[name + ".json"] = json{{"name", name},
									   {"scope", row.at("scope")},
									   {"core_required", row.at("core_required")},
									   {"hooks", row.at("hooks")}};
	}
	return goldens;
}

/// Hook goldens: the subscribers of each hook that has at least one. One document per hook, so a subscriber change
/// touches one file, and two changes to different hooks never edit the same file. Observe hooks such as
/// "After:vkCmdDraw" map to "After.vkCmdDraw.json" (':' is not portable in file names).
std::map<std::string, json> HookGoldens(const json& description)
{
	std::map<std::string, json> goldens;
	for (const json& hook : description.at("hooks")) {
		if (hook.at("subscribers").empty()) {
			continue;
		}
		const std::string name = hook.at("name").get<std::string>();
		std::string file = name;
		std::ranges::replace(file, ':', '.');
		json document{{"hook", name}, {"subscribers", hook.at("subscribers")}};
		// Instrument subscribers are listed only when a hook has one, so plain hook goldens keep their shape.
		if (hook.contains("instrumenters")) {
			document["instrumenters"] = hook.at("instrumenters");
		}
		goldens[file + ".json"] = std::move(document);
	}
	return goldens;
}

/// Checks the JSON files in `dir` against `expected` (file name -> document). Update mode rewrites `dir`: it writes
/// every document and deletes any other .json file. Otherwise each document must match its file, and no .json file
/// may exist without a document (a row or hook that disappeared, or one added without its golden).
void CheckGoldenDirectory(const fs::path& dir, const std::map<std::string, json>& expected)
{
	if (UpdateGoldens_()) {
		fs::create_directories(dir);
		for (const auto& [file, document] : expected) {
			std::ofstream(dir / file) << document.dump(2) << '\n';
		}
		for (const auto& entry : fs::directory_iterator(dir)) {
			if (entry.path().extension() == ".json" && !expected.contains(entry.path().filename().string())) {
				fs::remove(entry.path());
			}
		}
		WARN("rewrote " << dir.string());
		return;
	}
	for (const auto& [file, document] : expected) {
		INFO("golden " << (dir / file).string()
					   << " is missing or changed; review, then rerun with PMON_UPDATE_GOLDEN=1");
		std::ifstream stream(dir / file);
		CHECK(stream.good());
		if (stream.good()) {
			std::stringstream contents;
			contents << stream.rdbuf();
			CHECK(json::parse(contents.str()) == document);
		}
	}
	for (const auto& entry : fs::directory_iterator(dir)) {
		const std::string file = entry.path().filename().string();
		if (entry.path().extension() == ".json") {
			INFO("golden " << entry.path().string()
						   << " has no row or hook; rerun with PMON_UPDATE_GOLDEN=1 to delete it");
			CHECK(expected.contains(file));
		}
	}
}

/// Per-composition golden: the enabled modules, the warnings, and the adapters that subscribe any hook (registration
/// order). Intercept rows are not listed: they follow from the subscriptions (see the invariant test).
json Project(const json& description)
{
	json enabled = json::array();
	for (const json& module : description.at("modules")) {
		if (module.at("enabled") == true) {
			enabled.push_back(module.at("name"));
		}
	}
	std::set<std::string> subscribing;
	for (const json& hook : description.at("hooks")) {
		for (const json& subscriber : hook.at("subscribers")) {
			subscribing.insert(subscriber.get<std::string>());
		}
	}
	json adapters = json::array();
	for (const json& adapter : description.at("adapters")) {
		if (subscribing.contains(adapter.get<std::string>())) {
			adapters.push_back(adapter);
		}
	}
	return {{"modules", enabled}, {"warnings", description.at("warnings")}, {"adapters", adapters}};
}
} // namespace

TEST_CASE("intercept golden: one file per entry point and one per hook with subscribers", "[unit][ci][vlay]")
{
	const json description = CanonicalDescribe();
	const fs::path dir = PMON_UNIT_GOLDEN_DIR;
	CheckGoldenDirectory(dir / "intercepts", EntryPointGoldens(description));
	CheckGoldenDirectory(dir / "hooks", HookGoldens(description));
}

TEST_CASE("production layer compositions match the composition golden", "[unit][ci][vlay]")
{
	json actual = json::object();
	for (const auto& [name, description] : ProductionDescribes()) {
		actual[name] = Project(description);
	}

	const std::string path = PMON_UNIT_GOLDEN_DIR "/vulkan_compositions.json"s;
	if (UpdateGoldens_()) {
		std::ofstream(path) << actual.dump(2) << '\n';
		WARN("rewrote " << path);
		return;
	}
	std::ifstream file(path);
	REQUIRE(file.good());
	std::stringstream contents;
	contents << file.rdbuf();
	const json golden = json::parse(contents.str());
	INFO("module or adapter composition changed; review, then rerun with PMON_UPDATE_GOLDEN=1 to accept:\n"
		 << actual.dump(2));
	CHECK(actual == golden);
}

TEST_CASE("intercept rows return detours exactly when core requires them or a subscribed hook needs them",
		  "[unit][ci][vlay]")
{
	// Independent of the core's own enable logic: the test reads only the subscriber lists and the row facts.
	std::vector<json> documents{CanonicalDescribe()};
	for (const auto& entry : ProductionDescribes()) {
		documents.push_back(entry.second);
	}
	for (const json& description : documents) {
		std::set<std::string> subscribedHooks;
		for (const json& hook : description.at("hooks")) {
			if (!hook.at("subscribers").empty()) {
				subscribedHooks.insert(hook.at("name").get<std::string>());
			}
		}
		for (const json& row : description.at("intercepts")) {
			const std::string name = row.at("name").get<std::string>();
			const bool anySubscribed = std::ranges::any_of(
				row.at("hooks"), [&](const json& hook) { return subscribedHooks.contains(hook.get<std::string>()); });
			const bool needed = row.at("core_required") == true || anySubscribed;
			INFO("row " << name);
			CHECK(row.at("subscribed") == anySubscribed);
			CHECK((row.at("returned") == "detour") == needed);
		}
	}
}