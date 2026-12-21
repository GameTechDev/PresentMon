// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <VulkanLayerCore/LayerContexts.h>
#include <VulkanLayerCore/AdapterRegistry.h>

#include <optional>
#include <string>
#include <vector>

namespace pmon::lin::vlay {
/// How the resolvers treat one intercept-table row.
struct InterceptDescription
{
	/// Vulkan entry point name.
	std::string name;
	/// Resolver scope token ("global", "instance", "device").
	std::string scope;
	/// True when the core always intercepts it.
	bool coreRequired = false;
	/// True when an adapter subscribed one of the hooks that need it.
	bool subscribed = false;
	/// Whether downstream exposes the entry point: device rows ask the device's vkGetDeviceProcAddr, instance rows
	/// the parent instance's vkGetInstanceProcAddr. Empty without a device, for global rows, and for instance rows
	/// when the parent instance is unknown.
	std::optional<bool> downstreamAvailable;
	/// True when the resolver returns the core detour; false when it returns the downstream pointer (never a
	/// detour for a non-global row whose downstream lacks the entry point).
	bool returnsDetour = false;
	/// Hook names the row's subscription keys name, in row order (the hooks whose subscribers enable the row).
	std::vector<std::string> hooks;
};

/// Subscribers of one adapter hook.
struct HookDescription
{
	/// Hook member function name (e.g. "MutatePresentAugment").
	std::string name;
	/// Subscribing adapters in registration order (fan-out order for forward hooks).
	std::vector<std::string> subscribers;
	/// The subscribers that record (instrument observe handlers), a subset of `subscribers` in registration order.
	/// Empty for every plain hook; the JSON omits the field when empty.
	std::vector<std::string> instrumenters;
};

/// Snapshot of the composed layer: adapters, per-hook subscribers, and the effective intercept table.
struct LayerDescription
{
	/// Identity of the device the snapshot was taken for (0 at composition).
	ContextId contextId = 0;
	/// Module table outcome and composition warnings.
	ifr::CompositionReport composition;
	/// Installed adapters in registration order.
	std::vector<std::string> adapters;
	/// Every hook the intercept table can fan out to, in table order (unsubscribed hooks list no subscribers).
	std::vector<HookDescription> hooks;
	/// Every intercept-table row, in table order.
	std::vector<InterceptDescription> intercepts;
};

/// Describes `registry` (null: pure pass-through) as the resolvers see it, for `device` when given (adds
/// downstream availability and the per-device resolver result).
[[nodiscard]] LayerDescription DescribeLayer(const AdapterRegistry* registry, const DeviceContext* device);
/// JSON object with `modules` (`name`, `enabled`, `implemented`), `warnings`, `adapters`,
/// `hooks` (`name`, `subscribers`, and `instrumenters` when the hook has an instrument subscriber), and `intercepts`
/// (`name`, `scope`, `core_required`, `subscribed`, `downstream_available` (null when unknown), `returned` = "detour"
/// or "downstream", `hooks` (hook names)), plus `context_id` when non-zero.
[[nodiscard]] std::string FormatLayerDescription(const LayerDescription& description);
} // namespace pmon::lin::vlay
