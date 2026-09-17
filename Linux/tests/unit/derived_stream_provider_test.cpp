// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "DerivedStreamProviderBase.h"
#include "StreamCoordinatorImpl.h"
#include "StreamRegistry.h"

#include <Measurement/StreamEvent.h>

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <latch>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace msr = pmon::lin::msr;

namespace {
class ConcurrentDerivedStub final : public msr::DerivedStreamProviderBase
{
public:
	ConcurrentDerivedStub(const msr::StreamRegistry& registry, msr::StreamCoordinatorImpl& coordinator)
		: DerivedStreamProviderBase(registry, coordinator)
	{}

	[[nodiscard]] std::string_view ProviderNamespace() const override { return "unit_derived_concurrent"; }

	[[nodiscard]] std::vector<msr::ProviderDeviceCatalog> DiscoverStreamsByDevice(msr::WorkloadPid) override
	{
		return {};
	}

	void OnUpstreamStreamEvent(const msr::StreamEvent&) override
	{
		upstreamHits_.fetch_add(1, std::memory_order_relaxed);
	}

	[[nodiscard]] std::size_t UpstreamHits() const { return upstreamHits_.load(std::memory_order_relaxed); }
private:
	std::atomic<std::size_t> upstreamHits_{0};
};

class RecordingSink final : public msr::IEventSink
{
public:
	void OnEvent(const msr::StreamEvent&) override {}
};

void SeedDerivedRegistry_(msr::StreamRegistry& registry)
{
	registry.Clear();
	msr::ResolvedStreamEntry upstream{};
	upstream.streamId = msr::StreamId{10};
	upstream.catalogId = "#upstream_metric";
	upstream.delivery = msr::StreamDelivery::Event;
	registry.AddResolved(upstream);

	msr::ResolvedStreamEntry derived{};
	derived.streamId = msr::StreamId{99};
	derived.catalogId = "#derived_out";
	derived.delivery = msr::StreamDelivery::Event;
	registry.AddResolved(derived);

	const std::string upstreamCatalog = "#upstream_metric";
	registry.IndexCatalogUpstreamDependencies("#derived_out", std::span<const std::string>(&upstreamCatalog, 1));
}
} // namespace

TEST_CASE("DerivedStreamProviderBase concurrent upstream OnEvent", "[unit][ci][derived_stream_provider]")
{
	msr::StreamRegistry registry;
	SeedDerivedRegistry_(registry);
	msr::StreamCoordinatorImpl coordinator;
	ConcurrentDerivedStub provider(registry, coordinator);
	RecordingSink sink;

	msr::ResolvedStreamBinding binding{};
	binding.streamId = msr::StreamId{99};
	binding.catalogId = "#derived_out";
	provider.ActivateStreamBinding(binding, sink, msr::WorkloadPid{}, std::nullopt);

	const msr::StreamId upstreamId{10};
	for (int i = 0; i < 100; ++i) {
		provider.OnEvent(msr::StreamEvent{.streamId = upstreamId, .value = static_cast<double>(i)});
	}
	REQUIRE(provider.UpstreamHits() == 100);

	constexpr int kThreads = 8;
	constexpr int kEventsPerThread = 250;
	std::latch start{kThreads};
	std::vector<std::thread> threads;
	for (int t = 0; t < kThreads; ++t) {
		threads.emplace_back([&] {
			start.arrive_and_wait();
			for (int i = 0; i < kEventsPerThread; ++i) {
				provider.OnEvent(msr::StreamEvent{.streamId = upstreamId, .value = static_cast<double>(i)});
			}
		});
	}
	for (std::thread& thread : threads) {
		thread.join();
	}

	REQUIRE(provider.UpstreamHits() == static_cast<std::size_t>(100 + kThreads * kEventsPerThread));
}
