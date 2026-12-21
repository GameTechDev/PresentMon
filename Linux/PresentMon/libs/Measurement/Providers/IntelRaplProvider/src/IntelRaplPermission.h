// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <functional>
#include <optional>
#include <string>

namespace pmon::lin::util {
[[nodiscard]] bool ProcessHasUnixGroup(const std::string& groupName);
}

namespace pmon::lin::pcom {
/// Injectable readability check for RAPL sysfs paths (tests may stub).
using RaplPathReadable = std::function<bool(const std::string& energyPath)>;

/// True when the current process can read the RAPL energy_uj node (access probe).
[[nodiscard]] bool DefaultRaplEnergyPathReadable(const std::string& energyPath);

/// Injectable group membership probe (tests may stub).
using RaplUnixGroupMembership = std::function<bool(const std::string& groupName)>;

/// User-facing hint when RAPL sysfs exists but this process cannot read package energy (group membership, permissions).
[[nodiscard]] std::optional<std::string> IntelRaplPermissionHint(
	const std::string& intelRaplRoot = "/sys/class/powercap/intel-rapl",
	RaplPathReadable isReadable = DefaultRaplEnergyPathReadable,
	RaplUnixGroupMembership hasUnixGroup = pmon::lin::util::ProcessHasUnixGroup);

/// User-facing hint when RAPL is unavailable on this recorder (group membership, permissions).
[[nodiscard]] std::optional<std::string> IntelRaplPermissionHintForProcess();

/// Logs `IntelRaplPermissionHintForProcess()` at most once per process (discovery-time permission guidance).
void LogIntelRaplPermissionHintOnce();
} // namespace pmon::lin::pcom
