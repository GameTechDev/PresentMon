// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <CommonUtilities/StrongScalar.h>

#include <cstdint>

namespace pmon::lin::util {
/// Monotonic or session-relative time in nanoseconds (e.g. CLOCK_MONOTONIC samples).
PMON_STRONG_SCALAR(TimestampNs, std::uint64_t)
} // namespace pmon::lin::util

namespace std {
PMON_STRONG_SCALAR_HASHER(pmon::lin::util::TimestampNs)
} // namespace std
