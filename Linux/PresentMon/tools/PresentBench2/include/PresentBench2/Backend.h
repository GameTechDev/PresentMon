// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <PresentBench2/Config.h>

#include <cstdint>

namespace pmon::lin::pb2 {
/// Per-frame render inputs supplied by the frame loop.
struct FrameInfo
{
	/// One-based application frame id.
	uint32_t frameId = 0;
	/// Scene clock seconds used for cube rotation.
	float sceneTimeSec = 0.f;
	/// Clears to submit this frame.
	uint32_t clears = 1;
	/// Fragment busy-loop iterations for this frame.
	uint32_t gpuLoad = 0;
};

/// Result of one Present call.
struct PresentResult
{
	/// Number of presents emitted (normally 1).
	uint32_t framesPresented = 1;
};

/// Vulkan (or fake) render/present backend used by RunFrameLoop.
class IRenderBackend
{
public:
	virtual ~IRenderBackend() = default;
	/// Wait until a frames-in-flight slot is free.
	virtual void WaitForFrameSlot() = 0;
	/// Record and submit GPU work for the frame.
	virtual void Render(const FrameInfo& info) = 0;
	/// Present the rendered image.
	virtual PresentResult Present(const FrameInfo& info) = 0;
	/// Returns the effective present mode of the active swapchain.
	[[nodiscard]] virtual VkPresentMode GetPresentMode() const = 0;
};
} // namespace pmon::lin::pb2
