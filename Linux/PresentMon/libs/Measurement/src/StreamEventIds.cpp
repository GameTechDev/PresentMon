// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "StreamEventIds.h"
#include "Measurement/StreamEvent.h"
#include <cstdint>

namespace pmon::lin::msr {
namespace {
/// Process-wide monotonic counters; reset together on new capture session via emit sink.
std::uint32_t gNextEventId = 1;
std::uint32_t gNextGroupId = 1;
std::uint32_t gNextActivityId = 1;
} // namespace

void ResetStreamEventIdSequence() { gNextEventId = 1; }

EventId AllocateStreamEventId() { return EventId{gNextEventId++}; }

void ResetGroupIdSequence() { gNextGroupId = 1; }

GroupId AllocateGroupId() { return GroupId{gNextGroupId++}; }

void ResetActivityIdSequence() { gNextActivityId = 1; }

ActivityId AllocateActivityId() { return ActivityId{gNextActivityId++}; }
} // namespace pmon::lin::msr
