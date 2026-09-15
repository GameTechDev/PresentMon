// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "DeviceFingerprint.h"

#include <cctype>
#include <cstdio>
#include <fstream>
#include <string>
#include <string_view>

namespace pmon::lin::msr {
namespace {
/// Strips trailing whitespace and newlines from sysfs or popen line reads.
[[nodiscard]] std::string TrimTrailingWhitespace_(std::string value)
{
	while (!value.empty() && (value.back() == '\n' || value.back() == '\r' || value.back() == ' ')) {
		value.pop_back();
	}
	return value;
}

/// True when sysfs `device` file holds a hex id token rather than a marketing name.
[[nodiscard]] bool LooksLikePciDeviceIdToken_(const std::string_view value)
{
	if (value.size() < 3 || value[0] != '0' || (value[1] != 'x' && value[1] != 'X')) {
		return false;
	}
	for (std::size_t i = 2; i < value.size(); ++i) {
		if (!std::isxdigit(static_cast<unsigned char>(value[i]))) {
			return false;
		}
	}
	return true;
}

/// Fallback display name via `lspci -s` when sysfs only exposes a device id token.
[[nodiscard]] std::string ReadPciDeviceDisplayNameFromLspci_(const std::string_view pciBdf)
{
	const std::string command = "lspci -s " + std::string(pciBdf) + " 2>/dev/null";
	FILE* pipe = popen(command.c_str(), "r");
	if (pipe == nullptr) {
		return {};
	}
	std::string line;
	std::array<char, 512> buffer{};
	if (fgets(buffer.data(), static_cast<int>(buffer.size()), pipe) != nullptr) {
		line = TrimTrailingWhitespace_(buffer.data());
	}
	pclose(pipe);
	const auto colon = line.find(": ");
	if (colon == std::string::npos) {
		return {};
	}
	std::string description = line.substr(colon + 2);
	const auto rev = description.rfind(" (rev");
	if (rev != std::string::npos) {
		description = description.substr(0, rev);
	}
	return TrimTrailingWhitespace_(std::move(description));
}
} // namespace

std::string ReadPciDeviceDisplayName(const std::string_view pciBdf)
{
	if (pciBdf.empty()) {
		return {};
	}
	const std::string path = std::string("/sys/bus/pci/devices/") + std::string(pciBdf) + "/device";
	std::ifstream file(path);
	std::string fromSysfs;
	if (file) {
		std::getline(file, fromSysfs);
		fromSysfs = TrimTrailingWhitespace_(std::move(fromSysfs));
	}
	if (!fromSysfs.empty() && !LooksLikePciDeviceIdToken_(fromSysfs)) {
		return fromSysfs;
	}
	const std::string fromLspci = ReadPciDeviceDisplayNameFromLspci_(pciBdf);
	if (!fromLspci.empty()) {
		return fromLspci;
	}
	return fromSysfs;
}
DeviceFingerprint DeviceFingerprint::GraphicsAdapter(const std::string pciBdf, const std::string deviceName)
{
	return DeviceFingerprint{.pciBdf = pciBdf, .deviceName = deviceName};
}

bool FingerprintsMerge(const DeviceFingerprint& a, const DeviceFingerprint& b)
{
	return a.pciBdf && b.pciBdf && *a.pciBdf == *b.pciBdf;
}
} // namespace pmon::lin::msr
