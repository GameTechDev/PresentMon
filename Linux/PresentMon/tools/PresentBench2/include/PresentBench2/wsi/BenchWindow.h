// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <PresentBench2/Config.h>

#include <vulkan/vulkan_core.h>

#include <memory>
#include <vector>

namespace pmon::lin::pb2 {
/// Window + Vulkan surface abstraction for Wayland and XCB.
class IBenchWindow
{
public:
	virtual ~IBenchWindow() = default;
	/// Drains pending window-system events; returns false when the window should close.
	[[nodiscard]] virtual bool ProcessEvents() = 0;
	/// True after the user/compositor requested close.
	[[nodiscard]] virtual bool CloseRequested() const = 0;
	/// Instance extensions required for CreateSurface.
	[[nodiscard]] virtual std::vector<const char*> RequiredInstanceExtensions() const = 0;
	/// Creates a VkSurfaceKHR for the given instance (owned by the caller thereafter).
	[[nodiscard]] virtual VkSurfaceKHR CreateSurface(VkInstance instance) = 0;
	/// Current client extent in pixels.
	[[nodiscard]] virtual VkExtent2D GetExtent() const = 0;
	/// Resolved WSI backend actually used.
	[[nodiscard]] virtual WsiBackend Backend() const = 0;
};

/// Resolves Auto WSI and constructs Wayland or XCB window.
[[nodiscard]] std::unique_ptr<IBenchWindow> CreateBenchWindow(const BenchConfig& config);
/// Resolves Auto to Wayland when WAYLAND_DISPLAY is set, else XCB.
[[nodiscard]] WsiBackend ResolveWsi(WsiBackend requested);
} // namespace pmon::lin::pb2
