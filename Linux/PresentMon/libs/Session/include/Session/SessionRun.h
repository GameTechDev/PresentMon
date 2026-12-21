// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>

namespace pmon::lin::ses {
enum class SessionTimingControl
{
	RunUntilChildExit,
	Timed,
	HotkeyToggle,
	SignalToggle,
};

enum class SessionSupervisorLayout
{
	Direct,
	Supervisor,
};

struct SessionResult
{
	std::uint64_t captureFrameCount = 0;
	std::optional<int> childExitCode;
	std::string errorMessage;
};

struct ChildFrameworkLogOptions
{
	std::string destination;
	std::string level;
	/// Framework log format: `text` or `jsonl` (default text).
	std::string format = "text";
};

struct SessionRunOptions
{
	SessionTimingControl timingControl = SessionTimingControl::RunUntilChildExit;
	std::optional<double> durationSeconds;
	std::optional<double> stopSeconds;
	std::optional<double> delaySeconds;
	std::optional<std::string> hotkeyBindingSpec;
	std::optional<std::string> frameworkPath;
	std::optional<std::string> childWorkingDirectory;
	std::optional<ChildFrameworkLogOptions> childFrameworkLog;
	std::span<const std::string> childArgv;
	bool autoKillPresentTarget = true;
	/// Direct: supervisor process is the spawned child (`--`). Supervisor: long-lived supervisor; workloads connect.
	SessionSupervisorLayout supervisorLayout = SessionSupervisorLayout::Direct;
	/// Present-based workload lock with supervisor deny-list (e.g. Steam client processes).
	bool supervisorPresenterBlocklist = false;
	/// Spawn `steam` as supervisor and run Steam client teardown when the session ends.
	bool supervisorSpawnSteamClient = false;
	/// Enable the in-process overlay in the layer and push telemetry to it over the overlay channel.
	bool overlay = false;
	/// `--graphics-api` token selecting the injection method (`auto`, `vulkan`, `opengl`).
	std::string graphicsApi = "auto";
	/// Umbrella for all agent facilities (currently the snapshot service). Implies `enableSnapshot`.
	bool agentMode = false;
	/// Enable only the snapshot capability: the remote control server and inspection module. Implied by `agentMode`.
	bool enableSnapshot = false;

	/// True when the snapshot capability is requested, by `enableSnapshot` or implied by `agentMode`.
	[[nodiscard]] bool SnapshotEnabled() const { return agentMode || enableSnapshot; }
};

/// Directory containing the presentmon executable; empty when it cannot be resolved.
[[nodiscard]] std::string ResolveExecutableDirectory();
/// Absolute form of `path` (weakly canonical when possible); empty for empty input; unchanged when it cannot be
/// resolved.
[[nodiscard]] std::string ResolveAbsoluteDirectory(const std::string& path);
} // namespace pmon::lin::ses
