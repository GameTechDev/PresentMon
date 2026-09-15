// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Session/SessionRun.h>

#include <optional>
#include <span>
#include <string>
#include <sys/types.h>
#include <vector>

namespace pmon::lin::ses {
struct CaptureSessionSupervisorPlan
{
	std::vector<std::string> argv;
	std::optional<std::string> workingDirectory;
};

void ResolveCaptureSupervisorPlan(const SessionRunOptions& options, CaptureSessionSupervisorPlan& plan);
[[nodiscard]] pid_t SpawnCaptureSupervisor(const CaptureSessionSupervisorPlan& plan,
										   std::span<const std::string> extraEnv);
} // namespace pmon::lin::ses
