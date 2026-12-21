// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <cstdint>

namespace pmon::lin::util::sys {
/// Process-wide fork generation: 0 in the original process, incremented in every child right after fork()
/// (pthread_atfork child handler, registered on first call). Connection owners compare the value they
/// connected under against the current one and reconnect in the child instead of sharing the parent's socket.
[[nodiscard]] uint32_t CurrentForkGeneration();
} // namespace pmon::lin::util::sys
