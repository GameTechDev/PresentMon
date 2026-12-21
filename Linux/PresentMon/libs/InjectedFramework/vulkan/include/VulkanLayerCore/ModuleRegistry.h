// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <memory>
#include <string>
#include <vector>

namespace pmon::lin::ifr {
class Framework;
}

namespace pmon::lin::vlay {
class IVulkanAdapter;

/// What a module factory may use while composing: the process runtime and the composition warnings.
struct ModuleInstallContext
{
	/// Process runtime (module services and configuration); outlives the factory call.
	ifr::Framework& runtime;
	/// Composition warnings the factory reports (shown in framework.describe and logged by the composer).
	std::vector<std::string>& warnings;
};

/** Builds one module's adapter, or returns null when the module is not installed in this process (for example the
 * inspection port is inactive). Called only when the module's token is requested. */
using ModuleFactory = std::unique_ptr<IVulkanAdapter> (*)(ModuleInstallContext& context);

/** One injected Vulkan module: the token that enables it, where it sits in hook order, and how to build it. Orders are
 * spaced so modules slot in without renumbering: present 100, overlay 300, inspection 400,
 * inspection-composed 410. */
struct VulkanModuleInfo
{
	/// PMON_MODULES token (the ifr::k*Module constants or a module's own token).
	const char* token = nullptr;
	/// Composition order; lower values run earlier (hook order). Tokens must be unique.
	int order = 0;
	/// Factory the composer calls when the token is requested.
	ModuleFactory create = nullptr;
};

/// Adds `module` to the process registry. Called during static initialization (through VulkanModuleRegistrar) and
/// by nothing else.
void RegisterVulkanModule(const VulkanModuleInfo& module);

/// Every registered module, sorted by order and then token, so composition is deterministic across link orders.
[[nodiscard]] std::vector<VulkanModuleInfo> RegisteredVulkanModules();

/** Registers one module when constructed. A module's adapter .cpp declares a namespace-scope `const
 * VulkanModuleRegistrar` in its anonymous namespace; the module's library is linked whole-archive so the registrar runs
 * at layer load. */
class VulkanModuleRegistrar
{
public:
	/// Registers `module` (see RegisterVulkanModule).
	explicit VulkanModuleRegistrar(const VulkanModuleInfo& module);
};
} // namespace pmon::lin::vlay
