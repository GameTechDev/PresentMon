// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <VulkanLayerCore/ModuleRegistry.h>

#include <algorithm>
#include <string>

namespace pmon::lin::vlay {
namespace {
/// Process-wide module list. A function-local static, so registrars in other static objects may run in any order.
std::vector<VulkanModuleInfo>& GetRegistry_()
{
	static std::vector<VulkanModuleInfo> modules;
	return modules;
}
} // namespace

void RegisterVulkanModule(const VulkanModuleInfo& module) { GetRegistry_().push_back(module); }

std::vector<VulkanModuleInfo> RegisteredVulkanModules()
{
	std::vector<VulkanModuleInfo> modules = GetRegistry_();
	// Hook order first; the token breaks ties so two registrations never swap places between builds.
	std::ranges::sort(modules, [](const VulkanModuleInfo& lhs, const VulkanModuleInfo& rhs) {
		if (lhs.order != rhs.order) {
			return lhs.order < rhs.order;
		}
		return std::string(lhs.token) < std::string(rhs.token);
	});
	return modules;
}

VulkanModuleRegistrar::VulkanModuleRegistrar(const VulkanModuleInfo& module) { RegisterVulkanModule(module); }
} // namespace pmon::lin::vlay
