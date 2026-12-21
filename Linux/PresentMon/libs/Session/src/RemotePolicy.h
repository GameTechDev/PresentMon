// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once

#include <Ipc/Inspection.h>
#include <Ipc/RemoteControl.h>

#include <cstdint>
#include <string>
#include <vector>

namespace pmon::lin::ses {
/// What the capture was started with. Decides which remote commands it serves and which inspection sections each may
/// capture.
struct RemotePolicy
{
	/// `--agent-mode`: enables the dump command and every inspection section.
	bool agentMode = false;
	/// `--overlay`: the overlay answers the UI tree and metrics sections and draws the overlay image.
	bool overlay = false;
};

/// A requested section the policy refuses, with the reason the client reports.
struct RemoteRefusal
{
	/// Refused InspectSection bit.
	ipc::InspectSection section = ipc::InspectSection::UiTree;
	/// Why the section is refused; names what would enable it.
	std::string reason{};
};

/// The policy answer for one request.
struct RemoteDecision
{
	/// InspectSection bits the recorder captures: requested and permitted. Zero whenever `refusal` is set.
	uint32_t granted = 0;
	/// Requested sections the policy refuses, in InspectSection bit order; the client reports each as unavailable.
	std::vector<RemoteRefusal> refused{};
	/// Non-empty when the whole request is refused and nothing is captured; the client receives it as an error.
	std::string refusal{};
};

/// Decides what `command` may capture under `policy`. `requested` is an InspectSection mask; bits that name no section
/// are ignored. Without `bestEffort` any refused section refuses the whole request; with it the permitted sections are
/// served and the rest are reported. Pure: no I/O and no state.
[[nodiscard]] RemoteDecision DecideRemoteRequest(const RemotePolicy& policy, ipc::RemoteCommand command,
												 uint32_t requested, bool bestEffort);
} // namespace pmon::lin::ses
