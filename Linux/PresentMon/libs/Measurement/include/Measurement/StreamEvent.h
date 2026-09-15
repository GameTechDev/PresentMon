// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <CommonUtilities/StrongScalar.h>
#include <CommonUtilities/TimestampNs.h>

#include <cstdint>
#include <optional>
#include <string>
#include <variant>

namespace pmon::lin::msr {
using TimestampNs = util::TimestampNs;

/// Payload for stream events and static measurement queries.
using StreamPayload = std::variant<double, std::uint64_t, std::uint32_t, std::int32_t, std::string>;

// Alternatives that `StreamPayloadAsDouble` can return must occupy one contiguous prefix of this
// variant (lowest indices first). Non-numeric payloads (e.g. `std::string`) belong after that block
// so conversion can use `index()` and a single bound instead of probing each type.

/// Returns a scalar when `value` holds a numeric alternative; `std::nullopt` for non-numeric members.
[[nodiscard]] std::optional<double> StreamPayloadAsDouble(const StreamPayload& value);

/// Monotonic per-session id assigned to each emitted stream event.
PMON_STRONG_SCALAR(EventId, std::uint32_t)
/// Opaque session stream handle (assigned at resolve; decipherable only inside Measurement).
PMON_STRONG_SCALAR(StreamId, std::uint32_t)
/// Session-local group identity; value 0 means none / unused.
PMON_STRONG_SCALAR(GroupId, std::uint32_t)
/// Session-local activity identity for correlating events that belong to one activity instance
/// (e.g. `#present_start_ms` / `#present_end_ms`). Value 0 means none / unused. The id is assigned
/// when the event is emitted and must not be changed afterward; each event belongs to at most one activity.
PMON_STRONG_SCALAR(ActivityId, std::uint32_t)

/// One measurement or activity sample emitted on an event-delivery catalog stream.
struct StreamEvent
{
	/// Monotonic event id assigned by the coordinator emit router.
	EventId eventId{};
	/// Optional correlation group (present pairs, multi-field samples).
	GroupId groupId{};
	/// Optional activity instance id for start/end style metrics.
	ActivityId activityId{};
	/// Resolved registry stream that produced this event.
	StreamId streamId{};
	/// Sample timestamp in session monotonic nanoseconds.
	TimestampNs timestampNs{};
	/// Typed payload (numeric or string depending on catalog stream).
	StreamPayload value = 0.0;
};
} // namespace pmon::lin::msr

namespace std {
PMON_STRONG_SCALAR_HASHER(pmon::lin::msr::EventId)
PMON_STRONG_SCALAR_HASHER(pmon::lin::msr::StreamId)
PMON_STRONG_SCALAR_HASHER(pmon::lin::msr::GroupId)
PMON_STRONG_SCALAR_HASHER(pmon::lin::msr::ActivityId)
} // namespace std
