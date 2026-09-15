// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <CommonUtilities/StrongScalar.h>

#include <cstdint>

namespace pmon::lin::msr {
/// Provider-local device row handle (unique within one provider instance per discover pass).
PMON_STRONG_SCALAR(ProviderDeviceId, std::uint32_t)

/// Linux PID of the presenting Vulkan workload; unset when `value` is null sentinel (-1).
PMON_NULLABLE_STRONG_SCALAR(WorkloadPid, int, -1)
} // namespace pmon::lin::msr

namespace std {
PMON_STRONG_SCALAR_HASHER(pmon::lin::msr::ProviderDeviceId)
PMON_STRONG_SCALAR_HASHER(pmon::lin::msr::WorkloadPid)
} // namespace std
