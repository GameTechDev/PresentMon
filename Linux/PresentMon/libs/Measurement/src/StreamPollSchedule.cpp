// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <Measurement/StreamPollSchedule.h>

#include <spdlog/spdlog.h>

namespace pmon::lin::msr {
namespace {
[[nodiscard]] bool HasAnyPollPeriod_(const StreamPollSchedule& schedule)
{
	return schedule.defaultPeriodNs || schedule.minPeriodNs || schedule.maxPeriodNs;
}
} // namespace

bool StreamUsesSubscriptionPoll(const StreamPollSchedule& schedule) { return schedule.mode == StreamPollMode::Polled; }

std::optional<std::uint64_t> ResolveLoadoutPollPeriodNs(const StreamPollSchedule& schedule)
{
	if (!StreamUsesSubscriptionPoll(schedule)) {
		return std::nullopt;
	}
	return schedule.defaultPeriodNs;
}

void AuditPollScheduleCatalogContract(const std::string_view catalogId, const StreamPollSchedule& schedule)
{
	if (StreamUsesSubscriptionPoll(schedule)) {
		if (!schedule.defaultPeriodNs || !schedule.minPeriodNs || !schedule.maxPeriodNs) {
			spdlog::warn(
				"catalog poll schedule: {} mode=polled must set default_period_ns, min_period_ns, and max_period_ns",
				catalogId);
		}
		return;
	}
	if (HasAnyPollPeriod_(schedule)) {
		spdlog::warn("catalog poll schedule: {} mode={} must not set poll period fields", catalogId,
					 static_cast<unsigned>(schedule.mode));
	}
}

std::optional<std::uint64_t> ClampSubscriptionPollPeriodNs(const std::string_view catalogId,
														   const StreamPollSchedule& schedule,
														   const std::optional<std::uint64_t>& requestedPeriodNs)
{
	if (!requestedPeriodNs) {
		return std::nullopt;
	}
	if (!StreamUsesSubscriptionPoll(schedule)) {
		spdlog::warn("SubscribeToStreams: catalog stream {} does not use subscription poll; ignoring period_ns={}",
					 catalogId, *requestedPeriodNs);
		return std::nullopt;
	}
	std::uint64_t clamped = *requestedPeriodNs;
	if (schedule.minPeriodNs && clamped < *schedule.minPeriodNs) {
		spdlog::warn("SubscribeToStreams: catalog stream {} poll period_ns={} below min_period_ns={}; clamping to min",
					 catalogId, clamped, *schedule.minPeriodNs);
		clamped = *schedule.minPeriodNs;
	}
	if (schedule.maxPeriodNs && clamped > *schedule.maxPeriodNs) {
		spdlog::warn("SubscribeToStreams: catalog stream {} poll period_ns={} above max_period_ns={}; clamping to max",
					 catalogId, clamped, *schedule.maxPeriodNs);
		clamped = *schedule.maxPeriodNs;
	}
	return clamped;
}
} // namespace pmon::lin::msr
