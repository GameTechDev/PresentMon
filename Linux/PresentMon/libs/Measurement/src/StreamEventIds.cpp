// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "StreamEventIds.h"
#include "Measurement/StreamEvent.h"

#include <atomic>
#include <cstdint>

namespace pmon::lin::msr {
namespace {
std::atomic<std::uint32_t> gNextEventId{1};
std::atomic<std::uint32_t> gNextGroupId{1};
std::atomic<std::uint32_t> gNextActivityId{1};
} // namespace

EventId AllocateStreamEventId() { return EventId{gNextEventId.fetch_add(1, std::memory_order_relaxed)}; }

GroupId AllocateGroupId() { return GroupId{gNextGroupId.fetch_add(1, std::memory_order_relaxed)}; }

ActivityId AllocateActivityId() { return ActivityId{gNextActivityId.fetch_add(1, std::memory_order_relaxed)}; }
} // namespace pmon::lin::msr
