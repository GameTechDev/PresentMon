// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "InjectedModuleTable.h"

#include "HousekeepingAdapter.h"

#include <VulkanLayerCore/IVulkanAdapter.h>
#include <VulkanLayerCore/ModuleRegistry.h>

#include <InjectedFramework/FrameworkConfig.h>
#include <InjectedFramework/FrameworkEnvironment.h>
#include <InjectedFramework/Log.h>

#include <Ipc/Wire.h>

#include <CommonUtilities/diag/EventCodes.h>
#include <CommonUtilities/diag/LogFields.h>
#include <CommonUtilities/log/LogLevel.h>

#include <algorithm>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace pmon::lin::vlay {
using namespace util;
using namespace std::string_literals;

InjectedModuleComposition ComposeVulkanAdapters(ifr::Framework& runtime)
{
	const ifr::FrameworkConfig& config = runtime.Config();
	// Modules register themselves (VulkanModuleRegistrar); this loop knows no module by name.
	const std::vector<VulkanModuleInfo> modules = RegisteredVulkanModules();
	std::vector<std::unique_ptr<IVulkanAdapter>> adapters;
	std::vector<std::string> moduleWarnings;
	ModuleInstallContext context{.runtime = runtime, .warnings = moduleWarnings};
	ifr::CompositionReport report;
	for (const VulkanModuleInfo& module : modules) {
		// A factory runs only for a requested token; a null adapter means the module is not installed in this process.
		std::unique_ptr<IVulkanAdapter> adapter;
		if (config.Requests(module.token)) {
			adapter = module.create(context);
		}
		const bool enabled = adapter != nullptr;
		if (enabled) {
			adapters.push_back(std::move(adapter));
			ifr::Log(log::Level::Info, "module '{}' enabled ({}={})", module.token, ipc::kIpcSocketEnv,
					 config.ipc.socketSpec.empty() ? "<unset>"s : config.ipc.socketSpec);
		}
		report.modules.push_back(ifr::ModuleStatus{.name = module.token, .enabled = enabled, .implemented = true});
	}
	for (const std::string& requested : config.modules) {
		if (std::ranges::any_of(modules, [&](const VulkanModuleInfo& module) { return requested == module.token; })) {
			continue;
		}
		report.modules.push_back(ifr::ModuleStatus{.name = requested, .enabled = false, .implemented = false});
		report.warnings.push_back("module '" + requested + "' is not implemented by the Vulkan injected framework");
		ifr::LogEvent(log::Level::Warn, diag::kFrameworkModuleUnimplemented,
					  diag::LogFields{}.Add("module", requested).Add("api", "vulkan"),
					  "{}: module '{}' is not implemented by the Vulkan injected framework; ignored",
					  ifr::kFrameworkModulesEnv, requested);
	}
	report.warnings.insert(report.warnings.begin(), moduleWarnings.begin(), moduleWarnings.end());
	// Housekeeping is registered first so forward hooks run before the modules' and reverse hooks after them.
	if (!adapters.empty()) {
		adapters.insert(adapters.begin(), std::make_unique<HousekeepingAdapter>(runtime));
	}
	return InjectedModuleComposition{.adapters = std::move(adapters), .report = std::move(report)};
}
} // namespace pmon::lin::vlay
