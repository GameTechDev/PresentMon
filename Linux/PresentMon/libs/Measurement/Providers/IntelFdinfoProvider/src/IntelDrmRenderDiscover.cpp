// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "IntelDrmRenderDiscover.h"

#include <array>
#include <dirent.h>
#include <string>
#include <unistd.h>

namespace pmon::lin::pcom {
namespace {
[[nodiscard]] std::string PciBdfFromRenderNode(const std::string& renderName)
{
	const std::string deviceLink = "/sys/class/drm/" + renderName + "/device";
	std::array<char, 512> buffer{};
	const ssize_t len = readlink(deviceLink.c_str(), buffer.data(), buffer.size() - 1);
	if (len <= 0) {
		return {};
	}
	buffer[static_cast<std::size_t>(len)] = '\0';
	const std::string target(buffer.data());
	const auto slash = target.find_last_of('/');
	if (slash == std::string::npos) {
		return target;
	}
	return target.substr(slash + 1);
}

[[nodiscard]] std::string DriverNameForRenderNode(const std::string& renderName)
{
	const std::string driverLink = "/sys/class/drm/" + renderName + "/device/driver";
	std::array<char, 512> buffer{};
	const ssize_t len = readlink(driverLink.c_str(), buffer.data(), buffer.size() - 1);
	if (len <= 0) {
		return {};
	}
	buffer[static_cast<std::size_t>(len)] = '\0';
	const std::string target(buffer.data());
	const auto slash = target.find_last_of('/');
	if (slash == std::string::npos) {
		return target;
	}
	return target.substr(slash + 1);
}
} // namespace

std::vector<IntelRenderNode> DiscoverIntelRenderNodesForDriver(const std::string& driverName)
{
	std::vector<IntelRenderNode> nodes;
	DIR* drmDir = opendir("/sys/class/drm");
	if (drmDir == nullptr) {
		return nodes;
	}
	while (const dirent* entry = readdir(drmDir)) {
		const std::string name(entry->d_name);
		if (!name.starts_with("renderD")) {
			continue;
		}
		if (DriverNameForRenderNode(name) != driverName) {
			continue;
		}
		const std::string bdf = PciBdfFromRenderNode(name);
		if (bdf.empty()) {
			continue;
		}
		nodes.push_back(IntelRenderNode{.renderName = name, .pciBdf = bdf});
	}
	closedir(drmDir);
	return nodes;
}
} // namespace pmon::lin::pcom
