// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "PresentRecorderProvider.h"

#include <Measurement/FrameClaim.h>
#include <Measurement/IEventSink.h>
#include <Measurement/IPresentSource.h>
#include <Measurement/StreamEvent.h>

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace msr = pmon::lin::msr;
namespace present = pmon::lin::msr::present;

namespace {
/// Present source that hands the test its present handler to drive.
class ManualPresentSource final : public msr::IPresentSource
{
public:
	[[nodiscard]] std::optional<int> LockedPresenterPid() const override { return std::nullopt; }
	void SetLockedPidHandler(std::function<void(int)>) override {}
	void SetPresentHandler(std::function<void(const msr::PresentSample&)> handler) override
	{
		presentHandler = std::move(handler);
	}

	/// Handler the provider installed (empty until bound).
	std::function<void(const msr::PresentSample&)> presentHandler;
};

/// Records the claims and events it sees, in arrival order.
class RecordingSession final : public msr::IFrameClaimListener, public msr::IEventSink
{
public:
	void OnFrameClaimed(const msr::FrameClaim& claim) override
	{
		claims.push_back(claim);
		arrivals.push_back("claim");
	}
	void OnEvent(const msr::StreamEvent& event) override
	{
		events.push_back(event);
		arrivals.push_back("event");
	}

	/// Claims in arrival order.
	std::vector<msr::FrameClaim> claims;
	/// Events in arrival order.
	std::vector<msr::StreamEvent> events;
	/// "claim" or "event" per arrival, so ordering across both is observable.
	std::vector<std::string> arrivals;
};

/// Binding of one present catalog row the provider emits.
msr::ResolvedStreamBinding Binding(const msr::StreamId streamId, const std::string& catalogId)
{
	return msr::ResolvedStreamBinding{
		.logicalDeviceId = std::nullopt,
		.streamId = streamId,
		.catalogId = catalogId,
		.providerDeviceId = std::nullopt,
	};
}

/// Present that starts at 1 ms and ends at 2 ms, from `serial` of surface 0x1000 in process 42.
msr::PresentSample Present(const uint64_t serial)
{
	return msr::PresentSample{
		.pid = 42,
		.surfaceId = 0x1000,
		.serial = serial,
		.swapchainHandle = 0xABC,
		.startNs = 1'000'000,
		.endNs = 2'000'000,
	};
}
} // namespace

TEST_CASE("Swapchain handle precedes the claim, and the claim precedes the present's fields sharing its group",
		  "[unit][ci][present]")
{
	msr::FrameClaimBus bus;
	RecordingSession session;
	bus.AddListener(session);
	ManualPresentSource source;
	present::PresentRecorderProvider provider;
	provider.BindSession(msr::ProviderServices{
		.presentSource = &source,
		.frameEvents = nullptr,
		.frameClaims = &bus,
	});
	provider.ActivateStreamBinding(Binding(msr::StreamId{1}, "#present_start_ms"), session, msr::WorkloadPid{},
								   std::nullopt);
	provider.ActivateStreamBinding(Binding(msr::StreamId{2}, "#time_in_present_ms"), session, msr::WorkloadPid{},
								   std::nullopt);
	provider.ActivateStreamBinding(Binding(msr::StreamId{3}, "#swapchain_handle"), session, msr::WorkloadPid{},
								   std::nullopt);
	REQUIRE(source.presentHandler);

	source.presentHandler(Present(5));

	REQUIRE(session.claims.size() == 1);
	const msr::FrameClaim& claim = session.claims.front();
	CHECK(claim.key == msr::FrameKey{.pid = 42, .surfaceId = 0x1000, .serial = 5});
	CHECK(claim.groupId.value != 0);
	CHECK(claim.timestampNs.value == 2'000'000);
	REQUIRE(session.arrivals.size() == 4);
	// The swapchain handle comes first so the group's chain is known to claim listeners; the claim follows it.
	CHECK(session.arrivals[0] == "event");
	CHECK(session.arrivals[1] == "claim");
	CHECK(session.arrivals[2] == "event");
	CHECK(session.arrivals[3] == "event");
	REQUIRE(session.events.size() == 3);
	for (const msr::StreamEvent& event : session.events) {
		CHECK(event.groupId == claim.groupId);
		CHECK(event.timestampNs.value == claim.timestampNs.value);
	}
}

TEST_CASE("Unbound present provider stops announcing presents but keeps emitting them", "[unit][ci][present]")
{
	msr::FrameClaimBus bus;
	RecordingSession session;
	bus.AddListener(session);
	ManualPresentSource source;
	present::PresentRecorderProvider provider;
	provider.BindSession(msr::ProviderServices{
		.presentSource = &source,
		.frameEvents = nullptr,
		.frameClaims = &bus,
	});
	provider.ActivateStreamBinding(Binding(msr::StreamId{1}, "#present_start_ms"), session, msr::WorkloadPid{},
								   std::nullopt);
	REQUIRE(source.presentHandler);

	source.presentHandler(Present(1));
	REQUIRE(session.claims.size() == 1);
	REQUIRE(session.events.size() == 1);

	provider.UnbindSession();
	source.presentHandler(Present(2));
	CHECK(session.claims.size() == 1);
	CHECK(session.events.size() == 2);
}

TEST_CASE("Present provider bound without a claim bus emits presents without claims", "[unit][ci][present]")
{
	RecordingSession session;
	ManualPresentSource source;
	present::PresentRecorderProvider provider;
	provider.BindSession(msr::ProviderServices{
		.presentSource = &source,
		.frameEvents = nullptr,
		.frameClaims = nullptr,
	});
	provider.ActivateStreamBinding(Binding(msr::StreamId{1}, "#present_start_ms"), session, msr::WorkloadPid{},
								   std::nullopt);
	REQUIRE(source.presentHandler);

	source.presentHandler(Present(1));
	CHECK(session.claims.empty());
	CHECK(session.events.size() == 1);
}
