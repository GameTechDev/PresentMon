// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "RemotePolicy.h"

#include <Inspection/InspectionChannelHandler.h>
#include <Ipc/Inspection.h>

#include <array>
#include <format>

namespace pmon::lin::ses {
namespace {
/// Mask of every section bit; requested bits outside it name no section and are ignored.
constexpr uint32_t kAllSectionBits_ =
	(uint32_t)ipc::InspectSection::UiTree | (uint32_t)ipc::InspectSection::Metrics | ipc::kInspectSurfaceSections;

/// True for sections the overlay module answers or draws, which exist only with --overlay.
[[nodiscard]] bool NeedsOverlay_(const ipc::InspectSection section)
{
	return section == ipc::InspectSection::UiTree || section == ipc::InspectSection::Metrics ||
		   section == ipc::InspectSection::SurfaceOverlay;
}

/// Sections `command` may capture under `policy`, as InspectSection bits.
[[nodiscard]] uint32_t PermittedSections_(const RemotePolicy& policy, const ipc::RemoteCommand command)
{
	// The snapshot command is the composed image only, whatever the capture enables.
	if (command == ipc::RemoteCommand::Snapshot) {
		return (uint32_t)ipc::InspectSection::SurfaceComposed;
	}
	uint32_t permitted = 0;
	for (const ipc::InspectSection section : insp::kInspectSections) {
		if (policy.overlay || !NeedsOverlay_(section)) {
			permitted |= (uint32_t)section;
		}
	}
	return permitted;
}

/// Refusal of the whole command, empty when `command` may run under `policy` at all.
[[nodiscard]] std::string CommandRefusal_(const RemotePolicy& policy, const ipc::RemoteCommand command)
{
	switch (command) {
	case ipc::RemoteCommand::Snapshot:
		return {};
	case ipc::RemoteCommand::Dump:
		return policy.agentMode ? std::string{} : std::string("dump requires --agent-mode");
	}
	return "unknown remote command";
}

/// Reason one section is refused for `command`, for a section the command's permitted set excludes.
[[nodiscard]] std::string SectionRefusal_(const ipc::RemoteCommand command, const ipc::InspectSection section)
{
	if (command == ipc::RemoteCommand::Snapshot) {
		return "snapshot serves only the composed image";
	}
	if (NeedsOverlay_(section)) {
		return "needs --overlay";
	}
	return "not permitted by this capture";
}

/// One line naming every refused section and its reason, for the client error message.
[[nodiscard]] std::string Summarize_(const std::vector<RemoteRefusal>& refused)
{
	std::string summary;
	for (const RemoteRefusal& refusal : refused) {
		if (!summary.empty()) {
			summary += "; ";
		}
		summary += std::format("{}: {}", ipc::InspectSectionToken(refusal.section), refusal.reason);
	}
	return summary;
}
} // namespace

RemoteDecision DecideRemoteRequest(const RemotePolicy& policy, const ipc::RemoteCommand command,
								   const uint32_t requested, const bool bestEffort)
{
	RemoteDecision decision{};
	// Commands the capture does not serve at all are refused before any section is looked at.
	decision.refusal = CommandRefusal_(policy, command);
	if (!decision.refusal.empty()) {
		return decision;
	}

	const uint32_t wanted = requested & kAllSectionBits_;
	const uint32_t permitted = PermittedSections_(policy, command);
	for (const ipc::InspectSection section : insp::kInspectSections) {
		if ((wanted & (uint32_t)section) != 0 && (permitted & (uint32_t)section) == 0) {
			decision.refused.push_back(RemoteRefusal{.section = section, .reason = SectionRefusal_(command, section)});
		}
	}
	decision.granted = wanted & permitted;

	// Strict requests (no --all) want every requested section; any refusal refuses the whole request.
	if (!decision.refused.empty() && !bestEffort) {
		decision.refusal = Summarize_(decision.refused);
	} else if (decision.granted == 0 && wanted != 0) {
		decision.refusal = "none of the requested sections is available: " + Summarize_(decision.refused);
	}
	if (!decision.refusal.empty()) {
		decision.granted = 0;
	}
	return decision;
}
} // namespace pmon::lin::ses
