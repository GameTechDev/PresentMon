// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Measurement/StreamPollSchedule.h>

namespace pmon::lin::pcom::poll {
inline constexpr std::uint64_t kTelemetryPollDefaultPeriodNs = 100'000'000ULL;
/// Lower bound for subscription overrides (~2.5 ms, Linux HZ=400 scheduler jiffy).
inline constexpr std::uint64_t kTelemetryPollMinPeriodNs = 2'500'000ULL;
inline constexpr std::uint64_t kTelemetryPollMaxPeriodNs = 1'000'000'000ULL;

inline constexpr pmon::lin::msr::StreamPollSchedule kPolledTelemetry{
	.mode = pmon::lin::msr::StreamPollMode::Polled,
	.defaultPeriodNs = std::optional<std::uint64_t>{kTelemetryPollDefaultPeriodNs},
	.minPeriodNs = std::optional<std::uint64_t>{kTelemetryPollMinPeriodNs},
	.maxPeriodNs = std::optional<std::uint64_t>{kTelemetryPollMaxPeriodNs}};

/// Minimum override for power and temperature sysfs (25 ms).
inline constexpr std::uint64_t kRelaxedPollMinPeriodNs = 25'000'000ULL;

inline constexpr pmon::lin::msr::StreamPollSchedule kPolledPower{
	.mode = pmon::lin::msr::StreamPollMode::Polled,
	.defaultPeriodNs = std::optional<std::uint64_t>{kTelemetryPollDefaultPeriodNs},
	.minPeriodNs = std::optional<std::uint64_t>{kRelaxedPollMinPeriodNs},
	.maxPeriodNs = std::optional<std::uint64_t>{kTelemetryPollMaxPeriodNs}};

inline constexpr pmon::lin::msr::StreamPollSchedule kPolledTemperature{
	.mode = pmon::lin::msr::StreamPollMode::Polled,
	.defaultPeriodNs = std::optional<std::uint64_t>{kTelemetryPollDefaultPeriodNs},
	.minPeriodNs = std::optional<std::uint64_t>{kRelaxedPollMinPeriodNs},
	.maxPeriodNs = std::optional<std::uint64_t>{kTelemetryPollMaxPeriodNs}};

inline constexpr pmon::lin::msr::StreamPollSchedule kEventDriven{
	.mode = pmon::lin::msr::StreamPollMode::EventDriven, .defaultPeriodNs = {}, .minPeriodNs = {}, .maxPeriodNs = {}};

inline constexpr pmon::lin::msr::StreamPollSchedule kStatic{
	.mode = pmon::lin::msr::StreamPollMode::Static, .defaultPeriodNs = {}, .minPeriodNs = {}, .maxPeriodNs = {}};

inline constexpr pmon::lin::msr::StreamPollSchedule kEpochSecondPolled{
	.mode = pmon::lin::msr::StreamPollMode::Polled,
	.defaultPeriodNs = std::optional<std::uint64_t>{1'000'000'000ULL},
	.minPeriodNs = std::optional<std::uint64_t>{1'000'000'000ULL},
	.maxPeriodNs = std::optional<std::uint64_t>{1'000'000'000ULL}};
} // namespace pmon::lin::pcom::poll
