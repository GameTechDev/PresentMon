// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <chrono>
#include <string>

namespace pmon::lin::ses {
/// True when a Steam client executable (basename `steam`) is running for the current uid.
[[nodiscard]] bool IsSteamClientRunning();

/// Resolves `steam` on PATH; empty when not found.
[[nodiscard]] std::string FindSteamExecutable();

/// Test seam: true when `exePath`'s final component is `steam`.
[[nodiscard]] bool IsSteamClientExePath(const std::string& exePath);

/// After daemon teardown: `steam -shutdown` if needed, then SIGTERM stray `steam` client processes.
void EnsureSteamClientStopped(std::chrono::milliseconds grace = std::chrono::seconds{10});
} // namespace pmon::lin::ses
