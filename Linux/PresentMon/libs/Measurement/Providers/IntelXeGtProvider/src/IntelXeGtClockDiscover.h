// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <optional>
#include <string>

namespace pmon::lin::pcom {
/// Finds the first xe GT `freq0/act_freq` sysfs path under a render node's tile0 tree.
[[nodiscard]] std::optional<std::string> DiscoverXeGtActFreqPathForRender(
	const std::string& renderName, const std::string& drmClassRoot = "/sys/class/drm");
} // namespace pmon::lin::pcom
