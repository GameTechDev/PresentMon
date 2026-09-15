// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <cstdint>

namespace pmon::lin::pcom {
/// Fast poll interval for provider bootstrap after activation (~2 jiffies at 400 Hz USER_HZ; 5 ms nominal).
inline constexpr std::uint64_t kProviderFastPollPeriodNs = 5'000'000ULL;
/// Number of fast-period poll wakes before restoring the session poll period for delta-based streams.
inline constexpr unsigned kProviderDeltaBootstrapPollCount = 2;
} // namespace pmon::lin::pcom
