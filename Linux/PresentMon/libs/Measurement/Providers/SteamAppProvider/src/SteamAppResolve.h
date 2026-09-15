// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace pmon::lin::msr::steam_app {
struct SteamAppIdentity
{
	std::optional<std::uint32_t> appId;
	std::string appName;
};

/// Resolves Steam app id/name for a presenting workload by walking its process tree.
[[nodiscard]] SteamAppIdentity ResolveSteamAppIdentity(int workloadPid, std::string_view procRoot = "/proc");

/// Reads `/proc/<pid>/comm` (truncated Linux comm, e.g. top/task name).
[[nodiscard]] std::optional<std::string> ReadProcessComm(int pid, std::string_view procRoot = "/proc");
} // namespace pmon::lin::msr::steam_app
