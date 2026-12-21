// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <VulkanLayerCore/AdapterRegistry.h>
#include <VulkanLayerCore/InterceptRow.h>

#include <vulkan/vulkan_core.h>

#include <span>

namespace pmon::lin::vlay {
/// Stable lowercase token for `scope` (describe output).
[[nodiscard]] const char* InterceptScopeToken(InterceptScope scope);

/// Adapts a typed detour to the table's PFN_vkVoidFunction getter (the typed cast is not a constant expression, so
/// rows hold a getter instead of the address).
template <auto Detour>
PFN_vkVoidFunction DetourAsVoidFunction()
{
	return reinterpret_cast<PFN_vkVoidFunction>(Detour);
}

/// Every core intercept row, in table order. Observe rows are owned by the installed AdapterRegistry and are not
/// part of this span.
[[nodiscard]] std::span<const InterceptRow> GetInterceptTable();
/// Row for `name`: a core row, else the observe row of `registry` (null registry: core rows only). Null when no row
/// serves `name`. The observe row points into `registry`, so the caller keeps it alive.
[[nodiscard]] const InterceptRow* FindInterceptRow(const char* name, const AdapterRegistry* registry);
/// True when an adapter subscribed one of the row's hooks. Null `registry` (pass-through) is never subscribed.
[[nodiscard]] bool IsInterceptSubscribed(const InterceptRow& row, const AdapterRegistry* registry);
/// True when the resolver should return the detour: the row is core-required or IsInterceptSubscribed. Downstream
/// availability (non-global rows) is checked separately by the resolvers.
[[nodiscard]] bool IsInterceptEnabled(const InterceptRow& row, const AdapterRegistry* registry);
} // namespace pmon::lin::vlay
