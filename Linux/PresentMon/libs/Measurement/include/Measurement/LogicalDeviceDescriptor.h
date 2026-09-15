// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <CommonUtilities/StrongScalar.h>

#include <cstdint>
#include <string_view>

namespace pmon::lin::msr {
/// Session-stable logical GPU adapter id (one per coordinator-merged physical adapter).
PMON_STRONG_SCALAR(LogicalDeviceId, std::uint32_t)

/// GPU adapter identity in StreamCatalog device sections.
struct LogicalDeviceDescriptor
{
	/// Coordinator-assigned logical adapter id for this capture session.
	LogicalDeviceId id{};
	/// Display name from merged provider fingerprints (may be empty).
	std::string_view name;
};
} // namespace pmon::lin::msr
