// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <PresentBench2/wsi/BenchWindow.h>

#include <cstdlib>
#include <stdexcept>

namespace pmon::lin::pb2 {
std::unique_ptr<IBenchWindow> CreateWaylandWindow(uint32_t width, uint32_t height);
std::unique_ptr<IBenchWindow> CreateXcbWindow(uint32_t width, uint32_t height);

WsiBackend ResolveWsi(WsiBackend requested)
{
	if (requested != WsiBackend::Auto) {
		return requested;
	}
	// Auto prefers X11 (XCB) whenever DISPLAY is set, so XWayland sessions keep the XCB path. Wayland is chosen only
	// when DISPLAY is absent and WAYLAND_DISPLAY is set.
	const char* display = std::getenv("DISPLAY");
	if (display != nullptr && display[0] != '\0') {
		return WsiBackend::Xcb;
	}
	const char* wayland = std::getenv("WAYLAND_DISPLAY");
	if (wayland != nullptr && wayland[0] != '\0') {
		return WsiBackend::Wayland;
	}
	return WsiBackend::Xcb;
}

std::unique_ptr<IBenchWindow> CreateBenchWindow(const BenchConfig& config)
{
	const WsiBackend resolved = ResolveWsi(config.wsi);
	switch (resolved) {
	case WsiBackend::Wayland:
		return CreateWaylandWindow(config.swap.width, config.swap.height);
	case WsiBackend::Xcb:
		return CreateXcbWindow(config.swap.width, config.swap.height);
	case WsiBackend::Auto:
		break;
	}
	throw std::runtime_error("CreateBenchWindow: unresolved WSI");
}
} // namespace pmon::lin::pb2
