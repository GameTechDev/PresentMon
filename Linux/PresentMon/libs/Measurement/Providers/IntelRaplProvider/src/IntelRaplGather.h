// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include "IntelRaplPermission.h"

#include "ReusableTextFile.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>

namespace pmon::lin::pcom {
/// Injectable readability check for RAPL sysfs paths (tests may stub).
using RaplPathReadable = std::function<bool(const std::string& energyPath)>;

/// Finds the first readable Intel RAPL package energy_uj sysfs node under intelRaplRoot.
[[nodiscard]] std::optional<std::string> DiscoverIntelRaplPackageEnergyPath(
	const std::string& intelRaplRoot = "/sys/class/powercap/intel-rapl",
	RaplPathReadable isReadable = DefaultRaplEnergyPathReadable);

/// Reads current microjoules from a RAPL energy_uj sysfs file (one-shot open).
[[nodiscard]] std::optional<uint64_t> ReadRaplEnergyUj(const std::string& energyPath);
/// Reads via an opened reusable reader (poll path).
[[nodiscard]] std::optional<uint64_t> ReadRaplEnergyUj(ReusableTextFile& energyFile);
/// Reads max_energy_range_uj for wrap-aware energy deltas.
[[nodiscard]] std::optional<uint64_t> ReadRaplMaxEnergyRangeUj(const std::string& energyPath);
} // namespace pmon::lin::pcom
