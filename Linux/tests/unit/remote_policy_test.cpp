// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "RemotePolicy.h"

#include <Ipc/Inspection.h>
#include <Ipc/RemoteControl.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cstdint>
#include <string>

namespace ipc = pmon::lin::ipc;
namespace ses = pmon::lin::ses;

namespace {
/// Every inspection section bit.
constexpr uint32_t kAllSections =
	(uint32_t)ipc::InspectSection::UiTree | (uint32_t)ipc::InspectSection::Metrics | ipc::kInspectSurfaceSections;
/// The sections that need --overlay.
constexpr uint32_t kOverlaySections = (uint32_t)ipc::InspectSection::UiTree | (uint32_t)ipc::InspectSection::Metrics |
									  (uint32_t)ipc::InspectSection::SurfaceOverlay;
constexpr uint32_t kComposed = (uint32_t)ipc::InspectSection::SurfaceComposed;
constexpr uint32_t kSwapchain = (uint32_t)ipc::InspectSection::SurfaceSwapchain;

/// Policy of a capture started with `--enable-snapshot` (snapshot only).
constexpr ses::RemotePolicy kSnapshotOnly{.agentMode = false, .overlay = false};
/// Policy of a capture started with `--agent-mode` but without `--overlay`.
constexpr ses::RemotePolicy kAgentNoOverlay{.agentMode = true, .overlay = false};
/// Policy of a capture started with `--agent-mode --overlay`.
constexpr ses::RemotePolicy kAgentOverlay{.agentMode = true, .overlay = true};
} // namespace

TEST_CASE("Snapshot serves the composed image under every snapshot-capable policy", "[unit][ci][remote][policy]")
{
	for (const ses::RemotePolicy policy : {kSnapshotOnly, kAgentNoOverlay, kAgentOverlay}) {
		const ses::RemoteDecision decision =
			ses::DecideRemoteRequest(policy, ipc::RemoteCommand::Snapshot, kComposed, false);
		CHECK(decision.refusal.empty());
		CHECK(decision.granted == kComposed);
		CHECK(decision.refused.empty());
	}
}

TEST_CASE("Snapshot refuses every section except the composed image", "[unit][ci][remote][policy]")
{
	// Even agent mode with overlay: the snapshot command is the composed image only.
	const ses::RemoteDecision decision =
		ses::DecideRemoteRequest(kAgentOverlay, ipc::RemoteCommand::Snapshot, kAllSections, true);
	CHECK(decision.granted == kComposed);
	REQUIRE(decision.refused.size() == 4);
	for (const ses::RemoteRefusal& refusal : decision.refused) {
		CHECK(refusal.section != ipc::InspectSection::SurfaceComposed);
		CHECK(refusal.reason == "snapshot serves only the composed image");
	}
	// Strict: the same request is refused as a whole.
	const ses::RemoteDecision strict =
		ses::DecideRemoteRequest(kAgentOverlay, ipc::RemoteCommand::Snapshot, kSwapchain, false);
	CHECK(strict.granted == 0);
	CHECK_THAT(strict.refusal,
			   Catch::Matchers::ContainsSubstring("swapchain: snapshot serves only the composed image"));
}

TEST_CASE("Dump is refused for the whole request without agent mode", "[unit][ci][remote][policy]")
{
	for (const uint32_t requested : {kComposed, kAllSections, 0u}) {
		for (const bool bestEffort : {false, true}) {
			const ses::RemoteDecision decision =
				ses::DecideRemoteRequest(kSnapshotOnly, ipc::RemoteCommand::Dump, requested, bestEffort);
			CHECK(decision.refusal == "dump requires --agent-mode");
			CHECK(decision.granted == 0);
			CHECK(decision.refused.empty());
		}
	}
}

TEST_CASE("Dump with agent mode and no overlay serves the surfaces and refuses the overlay sections",
		  "[unit][ci][remote][policy]")
{
	const ses::RemoteDecision decision =
		ses::DecideRemoteRequest(kAgentNoOverlay, ipc::RemoteCommand::Dump, kAllSections, true);
	CHECK(decision.refusal.empty());
	CHECK(decision.granted == (kSwapchain | kComposed));
	REQUIRE(decision.refused.size() == 3);
	for (const ses::RemoteRefusal& refusal : decision.refused) {
		CHECK((kOverlaySections & (uint32_t)refusal.section) != 0);
		CHECK(refusal.reason == "needs --overlay");
	}
}

TEST_CASE("Dump without best effort refuses the whole request when any requested section is refused",
		  "[unit][ci][remote][policy]")
{
	const ses::RemoteDecision decision =
		ses::DecideRemoteRequest(kAgentNoOverlay, ipc::RemoteCommand::Dump, kAllSections, false);
	CHECK(decision.granted == 0);
	CHECK(decision.refused.size() == 3);
	CHECK_THAT(decision.refusal, Catch::Matchers::ContainsSubstring("ui_tree: needs --overlay"));
	CHECK_THAT(decision.refusal, Catch::Matchers::ContainsSubstring("metrics: needs --overlay"));
	CHECK_THAT(decision.refusal, Catch::Matchers::ContainsSubstring("overlay: needs --overlay"));
}

TEST_CASE("Dump with best effort refuses only when nothing requested is available", "[unit][ci][remote][policy]")
{
	const ses::RemoteDecision none =
		ses::DecideRemoteRequest(kAgentNoOverlay, ipc::RemoteCommand::Dump, kOverlaySections, true);
	CHECK(none.granted == 0);
	CHECK_THAT(none.refusal, Catch::Matchers::ContainsSubstring("none of the requested sections is available"));

	const ses::RemoteDecision some =
		ses::DecideRemoteRequest(kAgentNoOverlay, ipc::RemoteCommand::Dump, kOverlaySections | kComposed, true);
	CHECK(some.refusal.empty());
	CHECK(some.granted == kComposed);
	CHECK(some.refused.size() == 3);
}

TEST_CASE("Dump with agent mode and overlay grants every section", "[unit][ci][remote][policy]")
{
	const ses::RemoteDecision decision =
		ses::DecideRemoteRequest(kAgentOverlay, ipc::RemoteCommand::Dump, kAllSections, false);
	CHECK(decision.refusal.empty());
	CHECK(decision.granted == kAllSections);
	CHECK(decision.refused.empty());
}

TEST_CASE("Dump of manifest only captures nothing and is not refused", "[unit][ci][remote][policy]")
{
	const ses::RemoteDecision decision = ses::DecideRemoteRequest(kAgentNoOverlay, ipc::RemoteCommand::Dump, 0, false);
	CHECK(decision.refusal.empty());
	CHECK(decision.granted == 0);
	CHECK(decision.refused.empty());
}

TEST_CASE("Request bits that name no section are ignored", "[unit][ci][remote][policy]")
{
	const ses::RemoteDecision decision =
		ses::DecideRemoteRequest(kAgentOverlay, ipc::RemoteCommand::Dump, 1u << 31, false);
	CHECK(decision.refusal.empty());
	CHECK(decision.granted == 0);
	CHECK(decision.refused.empty());
}
