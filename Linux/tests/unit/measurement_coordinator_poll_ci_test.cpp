// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "CallbackEventSink.h"
#include "MeasurementIpcTestHelpers.h"
#include "PollScheduler.h"
#include "StreamCoordinatorImpl.h"
#include "StreamProviderBase.h"

#include <Measurement/StreamCoordinator.h>

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>
#include <thread>
#include <vector>

namespace msr = pmon::lin::msr;
namespace pcom = pmon::lin::pcom;

namespace {
[[nodiscard]] msr::WorkloadPid DiscoveryWorkloadPid() { return msr::WorkloadPid{4242}; }

void ResolveImpl(msr::StreamCoordinatorImpl& impl, std::vector<std::unique_ptr<msr::IStreamProvider>> providers)
{
	impl.RegisterProviders(std::move(providers));
	impl.ResolveRegistry(DiscoveryWorkloadPid());
}

class CoordinatorPollProvider final : public msr::StreamProviderBase
{
public:
	explicit CoordinatorPollProvider(msr::PollScheduler& scheduler)
		: StreamProviderBase(scheduler)
	{}

	[[nodiscard]] std::string_view ProviderNamespace() const override { return "ci_poll"; }

	[[nodiscard]] std::vector<msr::ProviderDeviceCatalog> DiscoverStreamsByDevice(msr::WorkloadPid) override
	{
		msr::ProviderDeviceCatalog device{};
		device.streams.push_back(msr::ProviderStreamCatalogEntry{.catalogId = "#ci_coordinator_poll_metric",
																 .csvColumnName = "CiCoordinatorPoll",
																 .exportOrdinal = 900,
																 .priority = 10,
																 .streamBinding = msr::StreamBindingRequirement::None,
																 .delivery = msr::StreamDelivery::Event,
																 .available = true,
																 .pollSchedule = pcom::poll::kPolledTelemetry});
		return {device};
	}

	[[nodiscard]] std::size_t PollEmitCount() const { return pollEmitCount_.load(); }
protected:
	void OnPollStream_(msr::StreamId streamId, uint64_t nowNs) override
	{
		pollEmitCount_.fetch_add(1, std::memory_order_relaxed);
		EmitMeasurement(streamId, msr::TimestampNs{nowNs}, 1.0);
	}
private:
	std::atomic<std::size_t> pollEmitCount_{0};
};
} // namespace

TEST_CASE("StreamCoordinator dispatches poll scheduler wakes to subscribed provider", "[unit][ci][measurement]")
{
	msr::StreamCoordinatorImpl impl;
	auto provider = std::make_unique<CoordinatorPollProvider>(impl.pollScheduler_);
	auto* providerPtr = provider.get();
	std::vector<std::unique_ptr<msr::IStreamProvider>> providers;
	providers.push_back(std::move(provider));
	ResolveImpl(impl, std::move(providers));

	const auto row = pmon::lin::test::FindCatalogLeaf(impl.GetStreamCatalog(), "#ci_coordinator_poll_metric");
	REQUIRE(row.has_value());
	REQUIRE(row->entry.streamId.has_value());

	std::atomic<std::size_t> sinkEvents{0};
	const msr::StreamId streamId = *row->entry.streamId;
	msr::CallbackEventSink sink{[&](const msr::StreamEvent event) {
		if (event.streamId == streamId) {
			sinkEvents.fetch_add(1, std::memory_order_relaxed);
		}
	}};
	const std::vector<msr::StreamSubscribeRequest> subscribeRequests{
		{.catalogId = row->entry.catalogId, .logicalDeviceId = std::nullopt, .pollPeriodNs = 5'000'000ULL}};
	impl.SubscribeToStreams(subscribeRequests, sink);

	const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(200);
	while (sinkEvents.load(std::memory_order_relaxed) == 0 && std::chrono::steady_clock::now() < deadline) {
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	}
	REQUIRE(sinkEvents.load(std::memory_order_relaxed) > 0);
	REQUIRE(providerPtr->PollEmitCount() > 0);
}
