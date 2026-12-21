// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <VulkanLayerCore/HookKey.h>

#include <vulkan/vulkan_core.h>

#include <cstdint>
#include <span>

namespace pmon::lin::vlay {
/// Which proc-address resolver may hand out an intercept.
enum class InterceptScope : uint8_t
{
	/// Resolved without an instance and without asking downstream (vkCreateInstance, vkGetInstanceProcAddr).
	Global,
	/// Instance-level entry point (vkGetInstanceProcAddr only; detour only when the downstream instance exposes it).
	Instance,
	/// Device-level entry point (both resolvers; each returns the detour only when its downstream exposes it).
	Device,
};

/// One row of the intercept table: core rows (src/InterceptTable.cpp) and observe rows (owned by the installed
/// AdapterRegistry, one per observed command).
struct InterceptRow
{
	/// Vulkan entry point name.
	const char* name = nullptr;
	/// Returns the detour as a void function (casts are not constant expressions, so the row stores a getter).
	PFN_vkVoidFunction (*detour)() = nullptr;
	/// Resolver scope.
	InterceptScope scope = InterceptScope::Device;
	/// True when the core always needs the detour (routing, identities) regardless of subscriptions.
	bool coreRequired = false;
	/// Hooks whose subscription requires this detour (for core-required rows: hooks it fans out to).
	std::span<const HookKey> hooks{};
	/// True for observe rows. An observe detour routes by its first handle, so the resolvers hand it out only for a
	/// known device (or, for instance-level lookups, a known instance) whose downstream exposes the command.
	bool observe = false;
	/// True for a core row whose command also accepts observers: the core detour routes the call and runs the observe
	/// handlers itself (ObserveCommand::RunBefore/RunAfter), so the registry publishes observers to it and creates no
	/// observe row. Such a row enables when any observer of the command subscribes (its `hooks` include the keys).
	bool coreObservable = false;
};
} // namespace pmon::lin::vlay
