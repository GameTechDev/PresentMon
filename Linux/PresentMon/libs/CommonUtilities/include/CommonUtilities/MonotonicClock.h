// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <cstdint>

namespace pmon::lin::util {
/// CLOCK_MONOTONIC timestamp in nanoseconds (same clock as present events).
[[nodiscard]] int64_t MonotonicNowNs();
} // namespace pmon::lin::util
