// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "CallbackEventSink.h"
#include "IStreamProvider.h"
#include "MeasurementIpcTestHelpers.h"

#include <Measurement/StreamCoordinator.h>

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <barrier>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace msr = pmon::lin::msr;

namespace {
class CatalogStubProvider final : public msr::IStreamProvider
{
public:
	explicit CatalogStubProvider(std::string ns)
		: ns_(std::move(ns))
	{}

	[[nodiscard]] std::string_view ProviderNamespace() const override { return ns_; }

	[[nodiscard]] std::vector<msr::ProviderDeviceCatalog> DiscoverStreamsByDevice(msr::WorkloadPid) override
	{
		msr::ProviderDeviceCatalog device{};
		device.streams.push_back({.catalogId = "#coordinator_stub_metric",
								  .priority = 10,
								  .streamBinding = msr::StreamBindingRequirement::None,
								  .available = true});
		return {device};
	}

	void ActivateStreamBinding(const msr::ResolvedStreamBinding&, msr::IEventSink&, msr::WorkloadPid,
							   std::optional<std::uint64_t>) override
	{
		activateCount_.fetch_add(1, std::memory_order_relaxed);
	}

	void DeactivateAllBindings() override { deactivateCount_.fetch_add(1, std::memory_order_relaxed); }

	[[nodiscard]] std::size_t ActivateCount() const { return activateCount_.load(); }
	[[nodiscard]] std::size_t DeactivateCount() const { return deactivateCount_.load(); }
private:
	std::string ns_;
	std::atomic<std::size_t> activateCount_{0};
	std::atomic<std::size_t> deactivateCount_{0};
};

class EmitOnActivateStubProvider final : public msr::IStreamProvider
{
public:
	explicit EmitOnActivateStubProvider(std::string ns)
		: ns_(std::move(ns))
	{}

	[[nodiscard]] std::string_view ProviderNamespace() const override { return ns_; }

	[[nodiscard]] std::vector<msr::ProviderDeviceCatalog> DiscoverStreamsByDevice(msr::WorkloadPid) override
	{
		msr::ProviderDeviceCatalog device{};
		device.streams.push_back({.catalogId = "#coordinator_dual_sub_metric",
								  .priority = 10,
								  .streamBinding = msr::StreamBindingRequirement::None,
								  .available = true});
		return {device};
	}

	void ActivateStreamBinding(const msr::ResolvedStreamBinding& binding, msr::IEventSink& sink, msr::WorkloadPid,
							   std::optional<std::uint64_t>) override
	{
		sink.OnEvent(msr::StreamEvent{.streamId = binding.streamId, .value = 1.0});
	}

	void DeactivateAllBindings() override {}
private:
	std::string ns_;
};
} // namespace

TEST_CASE("StreamCoordinator duplicate subscriptions deliver activation emit to each sink",
		  "[unit][ci][stream_coordinator]")
{
	std::vector<std::unique_ptr<msr::IStreamProvider>> providers;
	providers.push_back(std::make_unique<EmitOnActivateStubProvider>("coordinator_dual_sub"));
	auto coordinator = std::make_unique<msr::StreamCoordinator>(std::move(providers));

	const auto row = pmon::lin::test::FindCatalogLeaf(*coordinator, "#coordinator_dual_sub_metric");
	REQUIRE(row.has_value());
	REQUIRE(row->entry.streamId.has_value());

	std::atomic<std::size_t> frameSinkEvents{0};
	std::atomic<std::size_t> summarySinkEvents{0};
	msr::CallbackEventSink frameSink{[&](const msr::StreamEvent event) {
		if (event.streamId == *row->entry.streamId) {
			frameSinkEvents.fetch_add(1, std::memory_order_relaxed);
		}
	}};
	msr::CallbackEventSink summarySink{[&](const msr::StreamEvent event) {
		if (event.streamId == *row->entry.streamId) {
			summarySinkEvents.fetch_add(1, std::memory_order_relaxed);
		}
	}};

	const std::vector<msr::StreamSubscribeRequest> request{
		{.catalogId = row->entry.catalogId, .logicalDeviceId = std::nullopt, .pollPeriodNs = std::nullopt}};
	coordinator->SubscribeToStreams(request, frameSink);
	REQUIRE(frameSinkEvents.load() == 1);
	REQUIRE(summarySinkEvents.load() == 0);

	coordinator->SubscribeToStreams(request, summarySink);
	REQUIRE(summarySinkEvents.load() == 1);
	REQUIRE(frameSinkEvents.load() == 2);
}

TEST_CASE("StreamCoordinator concurrent SubscribeToStreams with stub provider", "[unit][ci][stream_coordinator]")
{
	std::vector<std::unique_ptr<msr::IStreamProvider>> providers;
	auto stub = std::make_unique<CatalogStubProvider>("coordinator_stub");
	auto* stubPtr = stub.get();
	providers.push_back(std::move(stub));
	auto coordinator = std::make_unique<msr::StreamCoordinator>(std::move(providers));

	const auto row = pmon::lin::test::FindCatalogLeaf(*coordinator, "#coordinator_stub_metric");
	REQUIRE(row.has_value());

	std::atomic<std::size_t> sinkEvents{0};
	msr::CallbackEventSink sink{[&](const msr::StreamEvent) { sinkEvents.fetch_add(1, std::memory_order_relaxed); }};

	const std::vector<msr::StreamSubscribeRequest> request{
		{.catalogId = row->entry.catalogId, .logicalDeviceId = std::nullopt, .pollPeriodNs = std::nullopt}};

	constexpr int kThreads = 6;
	std::barrier start{kThreads + 1};
	std::vector<std::thread> threads;
	std::atomic<int> exceptions{0};
	for (int t = 0; t < kThreads; ++t) {
		threads.emplace_back([&] {
			start.arrive_and_wait();
			try {
				coordinator->SubscribeToStreams(request, sink);
			} catch (...) {
				exceptions.fetch_add(1, std::memory_order_relaxed);
			}
		});
	}
	start.arrive_and_wait();
	for (std::thread& thread : threads) {
		thread.join();
	}

	REQUIRE(exceptions.load() == 0);
	REQUIRE(stubPtr->ActivateCount() >= 1);
}

TEST_CASE("StreamCoordinator concurrent catalog read during subscribe", "[unit][ci][stream_coordinator]")
{
	std::vector<std::unique_ptr<msr::IStreamProvider>> providers;
	providers.push_back(std::make_unique<CatalogStubProvider>("coordinator_catalog"));
	auto coordinator = std::make_unique<msr::StreamCoordinator>(std::move(providers));

	msr::CallbackEventSink sink{[](const msr::StreamEvent) {}};
	const std::vector<msr::StreamSubscribeRequest> request{
		{.catalogId = "#coordinator_stub_metric", .logicalDeviceId = std::nullopt, .pollPeriodNs = std::nullopt}};

	std::atomic<bool> stop{false};
	std::thread reader([&] {
		while (!stop.load(std::memory_order_relaxed)) {
			const auto catalog = coordinator->GetStreamCatalog();
			(void)catalog;
		}
	});

	std::vector<std::thread> subscribers;
	for (int t = 0; t < 4; ++t) {
		subscribers.emplace_back([&] { coordinator->SubscribeToStreams(request, sink); });
	}
	for (std::thread& thread : subscribers) {
		thread.join();
	}
	stop.store(true);
	reader.join();
}

TEST_CASE("StreamCoordinator poll scheduler integration under concurrent subscribe",
		  "[unit][ci][stream_coordinator][assembly]")
{
	std::vector<std::unique_ptr<msr::IStreamProvider>> providers;
	providers.push_back(std::make_unique<CatalogStubProvider>("coordinator_poll_assembly"));
	auto coordinator = std::make_unique<msr::StreamCoordinator>(std::move(providers));

	msr::CallbackEventSink sink{[](const msr::StreamEvent) {}};
	const std::vector<msr::StreamSubscribeRequest> polled{
		{.catalogId = "#coordinator_stub_metric", .logicalDeviceId = std::nullopt, .pollPeriodNs = 1'000'000ULL}};

	std::vector<std::thread> threads;
	for (int t = 0; t < 3; ++t) {
		threads.emplace_back([&] { coordinator->SubscribeToStreams(polled, sink); });
	}
	for (std::thread& thread : threads) {
		thread.join();
	}
}

TEST_CASE("StreamCoordinator concurrent DescribeStream during SubscribeToStreams", "[unit][ci][stream_coordinator]")
{
	std::vector<std::unique_ptr<msr::IStreamProvider>> providers;
	providers.push_back(std::make_unique<CatalogStubProvider>("coordinator_describe"));
	auto coordinator = std::make_unique<msr::StreamCoordinator>(std::move(providers));

	const auto row = pmon::lin::test::FindCatalogLeaf(*coordinator, "#coordinator_stub_metric");
	REQUIRE(row.has_value());
	REQUIRE(row->entry.streamId.has_value());

	msr::CallbackEventSink sink{[](const msr::StreamEvent) {}};
	const std::vector<msr::StreamSubscribeRequest> request{
		{.catalogId = row->entry.catalogId, .logicalDeviceId = std::nullopt, .pollPeriodNs = std::nullopt}};

	std::atomic<bool> stop{false};
	std::thread describer([&] {
		while (!stop.load(std::memory_order_relaxed)) {
			(void)coordinator->DescribeStream(*row->entry.streamId);
		}
	});

	std::vector<std::thread> subscribers;
	for (int t = 0; t < 4; ++t) {
		subscribers.emplace_back([&] { coordinator->SubscribeToStreams(request, sink); });
	}
	for (std::thread& thread : subscribers) {
		thread.join();
	}
	stop.store(true);
	describer.join();
}
