// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <optional>
#include <string>

namespace pmon::lin::pcom {
/// True when the current process can read the RAPL energy_uj node (access probe).
[[nodiscard]] bool DefaultRaplEnergyPathReadable(const std::string& energyPath);

/// User-facing hint when RAPL is unavailable (group membership, permissions).
[[nodiscard]] std::optional<std::string> IntelRaplPermissionHintForProcess();

/// Logs `IntelRaplPermissionHintForProcess()` at most once per process (discovery-time permission guidance).
void LogIntelRaplPermissionHintOnce();
} // namespace pmon::lin::pcom
