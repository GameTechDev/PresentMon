// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "PollSourceReadState.h"

#include <spdlog/spdlog.h>

namespace pmon::lin::pcom {
void ResetPollSourceReadState(PollSourceReadState& state) noexcept { state = {}; }

void NotePollSourceReadSuccess(PollSourceReadState& state) noexcept
{
	state.everSucceeded = true;
	state.absenceLogged = false;
	state.brokenLogged = false;
}

void NotePollSourceReadFailure(PollSourceReadState& state, const std::string_view message,
							   const PollIoAbsenceExpectation absenceExpectation)
{
	if (state.everSucceeded) {
		if (!state.brokenLogged) {
			state.brokenLogged = true;
			spdlog::error("{}", message);
		}
		return;
	}
	if (state.absenceLogged) {
		return;
	}
	state.absenceLogged = true;
	if (absenceExpectation == PollIoAbsenceExpectation::Surprising) {
		spdlog::warn("{}", message);
	} else {
		spdlog::debug("{}", message);
	}
}
} // namespace pmon::lin::pcom
