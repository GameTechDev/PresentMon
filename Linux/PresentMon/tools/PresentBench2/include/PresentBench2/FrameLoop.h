// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <PresentBench2/Backend.h>
#include <PresentBench2/Config.h>
#include <PresentBench2/RunStatus.h>
#include <PresentBench2/wsi/BenchWindow.h>

#include <cstdint>
#include <string>

namespace pmon::lin::pb2 {
/// Outcome of RunFrameLoop.
struct FrameLoopResult
{
	/// Application frames completed.
	uint32_t appFrames = 0;
	/// Present calls completed.
	uint32_t presents = 0;
	/// True when the loop finished without error.
	bool ok = true;
	/// Failure message when ok is false.
	std::string error;
};

/// Runs the paced present loop until frame count, duration, quit, or window close.
[[nodiscard]] FrameLoopResult RunFrameLoop(const BenchConfig& config, IBenchWindow& window, IRenderBackend& backend,
										   RunStatusBoard& board);
} // namespace pmon::lin::pb2
