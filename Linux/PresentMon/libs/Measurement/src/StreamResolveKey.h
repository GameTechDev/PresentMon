// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT


#pragma once

#include <Measurement/LogicalDeviceDescriptor.h>

#include <optional>
#include <string>

namespace pmon::lin::msr {
/// Lookup key for matching a registry entry to a subscription or upstream resolve.
struct StreamResolveKey
{
	/// Canonical catalog id.
	std::string catalogId;
	/// GPU scope when the catalog row is per-adapter.
	std::optional<LogicalDeviceId> logicalDeviceId;
};
} // namespace pmon::lin::msr
