// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <string_view>

namespace pmon::lin::pcom {
/// How surprising it is that a telemetry source is absent before any successful read.
enum class PollIoAbsenceExpectation
{
	/// Missing optional sysfs / workload-scoped paths — log once at debug.
	EnvironmentOptional,
	/// Core host paths (e.g. /proc/stat) — log once at warn when never read successfully.
	Surprising,
};

struct PollSourceReadState
{
	bool everSucceeded = false;
	bool absenceLogged = false;
	bool brokenLogged = false;
};

void ResetPollSourceReadState(PollSourceReadState& state) noexcept;

void NotePollSourceReadSuccess(PollSourceReadState& state) noexcept;

void NotePollSourceReadFailure(
	PollSourceReadState& state, std::string_view message,
	PollIoAbsenceExpectation absenceExpectation = PollIoAbsenceExpectation::EnvironmentOptional);
} // namespace pmon::lin::pcom
