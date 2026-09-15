// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

namespace pmon::lin::msr {
/// Whether subscription \c pollPeriodNs drives sampling for this catalog row.
enum class StreamPollMode : std::uint8_t
{
	/// Polled providers use the subscription interval (see \ref StreamPollSchedule).
	Polled,
	/// Push/event path (layer IPC, derived recompute, etc.); subscription poll is ignored.
	EventDriven,
	/// \ref StreamDelivery::Static; not subscribable for poll.
	Static,
};

/// Provider-declared poll semantics for loadout defaults and subscription validation.
struct StreamPollSchedule
{
	StreamPollMode mode = StreamPollMode::EventDriven;
	/// Loadout / subscription default when \ref mode is \ref StreamPollMode::Polled (required for polled rows).
	std::optional<std::uint64_t> defaultPeriodNs;
	/// Required for polled rows together with \ref defaultPeriodNs and \ref maxPeriodNs.
	std::optional<std::uint64_t> minPeriodNs;
	/// Required for polled rows together with \ref defaultPeriodNs and \ref minPeriodNs.
	std::optional<std::uint64_t> maxPeriodNs;
};

[[nodiscard]] bool StreamUsesSubscriptionPoll(const StreamPollSchedule& schedule);

/// Loadout \c periodNs from \ref StreamPollSchedule::defaultPeriodNs when \ref mode is \ref StreamPollMode::Polled.
[[nodiscard]] std::optional<std::uint64_t> ResolveLoadoutPollPeriodNs(const StreamPollSchedule& schedule);

/// Validates provider catalog contract: polled rows must set default/min/max; other modes must not set periods.
void AuditPollScheduleCatalogContract(std::string_view catalogId, const StreamPollSchedule& schedule);

/// Resolves subscription \p requestedPeriodNs for \p schedule: ignores when not polled (with warn),
/// clamps to min/max when polled (with warn), or returns the request unchanged.
[[nodiscard]] std::optional<std::uint64_t> ClampSubscriptionPollPeriodNs(
	std::string_view catalogId, const StreamPollSchedule& schedule,
	const std::optional<std::uint64_t>& requestedPeriodNs);
} // namespace pmon::lin::msr
