// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <algorithm>
#include <cstdint>

namespace pmon::lin::pb2 {
/// Highest wl_compositor version used by PresentBench2.
inline constexpr uint32_t kSupportedWaylandCompositorVersion = 4;
/// Highest xdg_wm_base version used by PresentBench2.
inline constexpr uint32_t kSupportedXdgWmBaseVersion = 2;

/// Negotiates a Wayland global version without exceeding either peer.
[[nodiscard]] constexpr uint32_t SelectWaylandInterfaceVersion(uint32_t advertisedVersion, uint32_t supportedVersion)
{
	return std::min(advertisedVersion, supportedVersion);
}
} // namespace pmon::lin::pb2
