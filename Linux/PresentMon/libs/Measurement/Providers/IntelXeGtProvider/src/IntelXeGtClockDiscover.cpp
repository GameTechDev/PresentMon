// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "IntelXeGtClockDiscover.h"

#include <filesystem>
#include <string>

namespace fs = std::filesystem;

namespace pmon::lin::pcom {
std::optional<std::string> DiscoverXeGtActFreqPathForRender(const std::string& renderName,
															const std::string& drmClassRoot)
{
	const fs::path tile0 = fs::path(drmClassRoot) / renderName / "device" / "tile0";
	if (!fs::exists(tile0)) {
		return std::nullopt;
	}
	for (const fs::directory_entry& gtEntry : fs::directory_iterator(tile0)) {
		const std::string gtName = gtEntry.path().filename().string();
		if (!gtName.starts_with("gt")) {
			continue;
		}
		const fs::path rcsPath = gtEntry.path() / "engines" / "rcs";
		const fs::path actFreq = gtEntry.path() / "freq0" / "act_freq";
		if (!fs::exists(rcsPath) || !fs::exists(actFreq)) {
			continue;
		}
		return actFreq.string();
	}
	return std::nullopt;
}
} // namespace pmon::lin::pcom
