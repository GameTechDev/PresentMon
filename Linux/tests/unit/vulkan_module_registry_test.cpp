// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <VulkanLayerCore/ModuleRegistry.h>

#include <InjectedFramework/FrameworkEnvironment.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <string>
#include <vector>

namespace {
using pmon::lin::ifr::kInspectionComposedModule;
using pmon::lin::ifr::kInspectionModule;
using pmon::lin::ifr::kOverlayModule;
using pmon::lin::ifr::kPresentModule;
using pmon::lin::vlay::RegisteredVulkanModules;
using pmon::lin::vlay::VulkanModuleInfo;
} // namespace

TEST_CASE("vulkan module registry lists the built-in modules in hook order", "[unit][ci][vlay]")
{
	const std::vector<VulkanModuleInfo> modules = RegisteredVulkanModules();
	std::vector<std::string> tokens;
	for (const VulkanModuleInfo& module : modules) {
		tokens.emplace_back(module.token);
	}
	// Every built-in module self-registers from its own adapter source. The check is an invariant, not an exact list,
	// so a new module never edits this test: each built-in must be present, and the built-ins keep their hook order.
	const std::vector<std::string> builtins{kPresentModule, kOverlayModule, kInspectionModule,
											kInspectionComposedModule};
	for (const std::string& token : builtins) {
		REQUIRE(std::ranges::contains(tokens, token));
	}
	const auto position = [&tokens](const std::string& token) {
		return std::distance(tokens.begin(), std::ranges::find(tokens, token));
	};
	for (std::size_t i = 1; i < builtins.size(); ++i) {
		REQUIRE(position(builtins[i - 1]) < position(builtins[i]));
	}
}

TEST_CASE("vulkan module registry is sorted by order and token with unique tokens", "[unit][ci][vlay]")
{
	const std::vector<VulkanModuleInfo> modules = RegisteredVulkanModules();
	REQUIRE(modules.size() >= 2);
	for (size_t i = 1; i < modules.size(); ++i) {
		const VulkanModuleInfo& previous = modules[i - 1];
		const VulkanModuleInfo& current = modules[i];
		REQUIRE(previous.order <= current.order);
		if (previous.order == current.order) {
			REQUIRE(std::string(previous.token) < std::string(current.token));
		}
		REQUIRE(std::string(previous.token) != std::string(current.token));
	}
}

TEST_CASE("vulkan module registry entries carry a token and a factory", "[unit][ci][vlay]")
{
	for (const VulkanModuleInfo& module : RegisteredVulkanModules()) {
		REQUIRE(module.token != nullptr);
		REQUIRE(module.create != nullptr);
	}
}
