// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "IntelRaplPermission.h"

#include "IntelRaplGather.h"

#include <CommonUtilities/sys/ProcessGroups.h>

#include <spdlog/spdlog.h>

#include <mutex>
#include <optional>
#include <string>
#include <unistd.h>

namespace pmon::lin::pcom {
namespace {
using pmon::lin::util::ProcessHasUnixGroup;

[[nodiscard]] bool AnyPackageEnergyPathExists()
{
	for (int index = 0; index < 32; ++index) {
		const std::string domainDir = "/sys/class/powercap/intel-rapl/intel-rapl:" + std::to_string(index);
		if (access((domainDir + "/name").c_str(), R_OK) != 0) {
			continue;
		}
		if (access((domainDir + "/energy_uj").c_str(), F_OK) != 0) {
			continue;
		}
		return true;
	}
	return false;
}
} // namespace

bool DefaultRaplEnergyPathReadable(const std::string& energyPath) { return access(energyPath.c_str(), R_OK) == 0; }

std::optional<std::string> IntelRaplPermissionHintForProcess()
{
	if (!AnyPackageEnergyPathExists()) {
		return std::nullopt;
	}
	if (DiscoverIntelRaplPackageEnergyPath()) {
		return std::nullopt;
	}
	if (!ProcessHasUnixGroup("powercap")) {
		return std::string{"RAPL energy_uj not readable in this process (run sudo "
						   "./scripts/install-powercap-rapl-permissions.sh; if groups lacks powercap but "
						   "getent group powercap lists you, run newgrp powercap or reboot)"};
	}
	return std::string{"RAPL energy_uj not readable (run sudo ./scripts/install-powercap-rapl-permissions.sh)"};
}

void LogIntelRaplPermissionHintOnce()
{
	static std::once_flag once;
	std::call_once(once, [] {
		if (const auto raplHint = IntelRaplPermissionHintForProcess()) {
			spdlog::warn("cpu_power will be empty: {}", *raplHint);
		}
	});
}
} // namespace pmon::lin::pcom
