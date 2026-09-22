// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Measurement/StreamEvent.h>

namespace pmon::lin::msr {
/// Allocates the next process-wide `EventId`.
[[nodiscard]] EventId AllocateStreamEventId();

/// Allocates the next process-wide `GroupId`.
[[nodiscard]] GroupId AllocateGroupId();

/// Allocates the next process-wide `ActivityId`.
[[nodiscard]] ActivityId AllocateActivityId();
} // namespace pmon::lin::msr
