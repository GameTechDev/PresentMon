// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <cstdint>
#include <optional>
#include <string>

namespace pmon::lin::ses {
/// Comm / Steam identity captured at presenter lock-on (stable if the game exits before finalize).
struct LockedWorkloadIdentity
{
	std::string comm;
	std::optional<std::uint32_t> steamAppId;
	std::string steamAppName;
};
} // namespace pmon::lin::ses
