// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Aggregation/FrameRecord.h>
#include <Measurement/StreamCatalog.h>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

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
	std::vector<agg::FrameRecord> frameRecords;
	std::vector<pmon::lin::msr::CatalogStreamEntry> frameExportCatalog;
	uint64_t sessionStartNs = 0;
	std::optional<int> childExitCode;
	std::optional<int> workloadPid;
	std::string workloadName;
	std::optional<std::uint32_t> steamAppId;
	std::string steamAppName;
	/// Display name of the session-scoped GPU adapter (from static `#gpu_device_name` when available).
	std::string gpuDeviceName;
	std::string errorMessage;
};

struct ChildLayerLogOptions
{
	std::string destination;
	std::string level;
};

struct SessionRunOptions
{
	SessionTimingControl timingControl = SessionTimingControl::RunUntilChildExit;
	std::optional<double> durationSeconds;
	std::optional<double> stopSeconds;
	std::optional<double> delaySeconds;
	std::optional<std::string> hotkeyBindingSpec;
	std::optional<std::string> layerPath;
	std::optional<std::string> childWorkingDirectory;
	std::optional<ChildLayerLogOptions> childLayerLog;
	std::span<const std::string> childArgv;
	bool autoKillPresentTarget = true;
	/// Direct: supervisor process is the spawned child (`--`). Supervisor: long-lived supervisor; workloads connect.
	SessionSupervisorLayout supervisorLayout = SessionSupervisorLayout::Direct;
	/// Present-based workload lock with supervisor deny-list (e.g. Steam client processes).
	bool supervisorPresenterBlocklist = false;
	/// Spawn `steam` as supervisor and run Steam client teardown when the session ends.
	bool supervisorSpawnSteamClient = false;
};

[[nodiscard]] std::string ResolveExecutableDirectory();
/// Default layer directory: `<executable-dir>/vklayer` (manifest + `libpmon_vulkan_layer.so`).
[[nodiscard]] std::string ResolveDefaultLayerDirectory();
[[nodiscard]] std::string ResolveAbsoluteDirectory(const std::string& path);
} // namespace pmon::lin::ses
