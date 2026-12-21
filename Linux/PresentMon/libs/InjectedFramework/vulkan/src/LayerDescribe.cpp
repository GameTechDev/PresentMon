// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <VulkanLayerCore/LayerDescribe.h>

#include <VulkanLayerCore/InterceptTable.h>
#include "LayerDescribeEmit.h"

#include <InjectedFramework/Log.h>

#include <CommonUtilities/diag/EventCodes.h>
#include <CommonUtilities/diag/LogFields.h>
#include <CommonUtilities/log/LogLevel.h>

#include <algorithm>
#include <format>
#include <span>

namespace pmon::lin::vlay {
using namespace util;

namespace {
/// Appends `"text"` with JSON escaping.
void AppendJsonString_(std::string& out, const std::string& text)
{
	out += '"';
	diag::AppendJsonEscaped(out, text);
	out += '"';
}

/// Appends a JSON array of strings.
void AppendJsonStrings_(std::string& out, const std::vector<std::string>& values)
{
	out += '[';
	for (std::size_t i = 0; i < values.size(); ++i) {
		if (i > 0) {
			out += ',';
		}
		AppendJsonString_(out, values[i]);
	}
	out += ']';
}

/// JSON array of hook descriptions.
std::string FormatHooks_(const std::vector<HookDescription>& hooks)
{
	std::string out = "[";
	for (std::size_t i = 0; i < hooks.size(); ++i) {
		if (i > 0) {
			out += ',';
		}
		out += "{\"name\":";
		AppendJsonString_(out, hooks[i].name);
		out += ",\"subscribers\":";
		AppendJsonStrings_(out, hooks[i].subscribers);
		if (!hooks[i].instrumenters.empty()) {
			out += ",\"instrumenters\":";
			AppendJsonStrings_(out, hooks[i].instrumenters);
		}
		out += '}';
	}
	out += ']';
	return out;
}

/// JSON array of intercept descriptions.
std::string FormatIntercepts_(const std::vector<InterceptDescription>& intercepts)
{
	std::string out = "[";
	for (std::size_t i = 0; i < intercepts.size(); ++i) {
		const InterceptDescription& row = intercepts[i];
		if (i > 0) {
			out += ',';
		}
		out += "{\"name\":";
		AppendJsonString_(out, row.name);
		out += ",\"scope\":";
		AppendJsonString_(out, row.scope);
		out += ",\"hooks\":";
		AppendJsonStrings_(out, row.hooks);
		out += std::format(",\"core_required\":{},\"subscribed\":{},\"downstream_available\":{},\"returned\":\"{}\"}}",
						   row.coreRequired, row.subscribed,
						   row.downstreamAvailable ? (*row.downstreamAvailable ? "true" : "false") : "null",
						   row.returnsDetour ? "detour" : "downstream");
	}
	out += ']';
	return out;
}

/// JSON array of strings (adapter names, warnings).
std::string FormatStrings_(const std::vector<std::string>& values)
{
	std::string out;
	AppendJsonStrings_(out, values);
	return out;
}

/// JSON array of module table rows.
std::string FormatModules_(const std::vector<ifr::ModuleStatus>& modules)
{
	std::string out = "[";
	for (std::size_t i = 0; i < modules.size(); ++i) {
		if (i > 0) {
			out += ',';
		}
		out += "{\"name\":";
		AppendJsonString_(out, modules[i].name);
		out += std::format(",\"enabled\":{},\"implemented\":{}}}", modules[i].enabled, modules[i].implemented);
	}
	out += ']';
	return out;
}
} // namespace

LayerDescription DescribeLayer(const AdapterRegistry* registry, const DeviceContext* device)
{
	LayerDescription description;
	description.contextId = device != nullptr ? device->id : 0;
	if (registry != nullptr) {
		description.composition = registry->Report();
		for (std::size_t i = 0; i < registry->AdapterCount(); ++i) {
			description.adapters.push_back(registry->AdapterName(i));
		}
	}

	// Every row the resolvers can answer with: core and module rows, then the registry's observe rows.
	std::vector<InterceptRow> rows(GetInterceptTable().begin(), GetInterceptTable().end());
	if (registry != nullptr) {
		const std::span<const InterceptRow> observeRows = registry->ObserveRows();
		rows.insert(rows.end(), observeRows.begin(), observeRows.end());
	}

	// Hooks: every key the table can fan out to, first occurrence order.
	std::vector<HookKey> hookKeys;
	for (const InterceptRow& row : rows) {
		for (const HookKey key : row.hooks) {
			if (std::ranges::find(hookKeys, key) == hookKeys.end()) {
				hookKeys.push_back(key);
			}
		}
	}
	for (const HookKey key : hookKeys) {
		HookDescription hook{.name = key->name(), .subscribers = {}, .instrumenters = {}};
		if (registry != nullptr) {
			for (const AdapterRegistry::HookSubscribers& subscribers : registry->Subscriptions()) {
				if (subscribers.key != key) {
					continue;
				}
				for (const std::size_t index : subscribers.adapterIndices) {
					hook.subscribers.push_back(registry->AdapterName(index));
				}
				for (const std::size_t index : subscribers.instrumenterIndices) {
					hook.instrumenters.push_back(registry->AdapterName(index));
				}
			}
		}
		description.hooks.push_back(std::move(hook));
	}

	for (const InterceptRow& row : rows) {
		InterceptDescription intercept{
			.name = row.name,
			.scope = InterceptScopeToken(row.scope),
			.coreRequired = row.coreRequired,
			.subscribed = IsInterceptSubscribed(row, registry),
			.downstreamAvailable = std::nullopt,
			.returnsDetour = IsInterceptEnabled(row, registry),
			.hooks = {},
		};
		// Per device, mirror the resolvers: a non-global intercept is handed out only when downstream exposes it.
		// Device rows report vkGetDeviceProcAddr on this device, instance rows vkGetInstanceProcAddr on its parent.
		if (device != nullptr) {
			if (row.scope == InterceptScope::Device) {
				intercept.downstreamAvailable = device->getDeviceProcAddr != nullptr &&
												device->getDeviceProcAddr(device->device, row.name) != nullptr;
			} else if (row.scope == InterceptScope::Instance && device->instance &&
					   device->instance->getInstanceProcAddr != nullptr) {
				intercept.downstreamAvailable =
					device->instance->getInstanceProcAddr(device->instance->instance, row.name) != nullptr;
			}
			if (intercept.downstreamAvailable) {
				intercept.returnsDetour = intercept.returnsDetour && *intercept.downstreamAvailable;
			}
		}
		for (const HookKey key : row.hooks) {
			intercept.hooks.push_back(key->name());
		}
		description.intercepts.push_back(std::move(intercept));
	}
	return description;
}

std::string FormatLayerDescription(const LayerDescription& description)
{
	std::string out = "{";
	if (description.contextId != 0) {
		out += std::format("\"context_id\":{},", description.contextId);
	}
	out += "\"modules\":" + FormatModules_(description.composition.modules);
	out += ",\"warnings\":" + FormatStrings_(description.composition.warnings);
	out += ",\"adapters\":" + FormatStrings_(description.adapters);
	out += ",\"hooks\":" + FormatHooks_(description.hooks);
	out += ",\"intercepts\":" + FormatIntercepts_(description.intercepts);
	out += '}';
	return out;
}

void EmitLayerDescribe(const AdapterRegistry* registry, const DeviceContext* device, const char* reason)
{
	if (!ifr::LogEnabled(log::Level::Debug)) {
		return;
	}
	const LayerDescription description = DescribeLayer(registry, device);
	const auto detours = std::ranges::count_if(description.intercepts,
											   [](const InterceptDescription& row) { return row.returnsDetour; });
	diag::LogFields fields;
	fields.Add("reason", reason);
	if (description.contextId != 0) {
		fields.Add("context_id", description.contextId);
	}
	fields.AddJson("modules", FormatModules_(description.composition.modules))
		.AddJson("warnings", FormatStrings_(description.composition.warnings))
		.AddJson("adapters", FormatStrings_(description.adapters))
		.AddJson("hooks", FormatHooks_(description.hooks))
		.AddJson("intercepts", FormatIntercepts_(description.intercepts));
	const auto enabled = std::ranges::count_if(description.composition.modules,
											   [](const ifr::ModuleStatus& module) { return module.enabled; });
	ifr::LogEvent(log::Level::Debug, diag::kFrameworkDescribe, fields,
				  "layer composition ({}): {} module(s) enabled, {} adapter(s), {}/{} "
				  "intercepts active, {} warning(s)",
				  reason, enabled, description.adapters.size(), detours, description.intercepts.size(),
				  description.composition.warnings.size());
}
} // namespace pmon::lin::vlay
