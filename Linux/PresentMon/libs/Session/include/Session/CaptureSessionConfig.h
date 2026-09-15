// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Session/SessionCaptureOutputs.h>
#include <Session/SessionRun.h>

#include <filesystem>

namespace pmon::lin::ses {
/// Configuration for a capture session (future Console builds this from CLI).
struct CaptureSessionConfig
{
	SessionRunOptions runOptions{};
	SessionCaptureOutputOptions outputOptions{};
	std::filesystem::path outNameBase;

	void Validate() const;
	[[nodiscard]] bool IsToggleMode() const;
	[[nodiscard]] bool IsSupervisorMultiWorkload() const;
};
} // namespace pmon::lin::ses
