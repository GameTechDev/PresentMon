// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Measurement/StreamEvent.h>

namespace pmon::lin::msr {
/// Resets the process-wide monotonic stream event id counter (new capture session).
void ResetStreamEventIdSequence();

/// Allocates the next session-local `EventId`.
[[nodiscard]] EventId AllocateStreamEventId();

/// Resets the group id counter used to correlate related events.
void ResetGroupIdSequence();

/// Allocates the next `GroupId`.
[[nodiscard]] GroupId AllocateGroupId();

/// Resets the activity id counter for nested work attribution.
void ResetActivityIdSequence();

/// Allocates the next `ActivityId`.
[[nodiscard]] ActivityId AllocateActivityId();
} // namespace pmon::lin::msr
