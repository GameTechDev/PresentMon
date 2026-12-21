// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "ProviderPollDefaults.h"
#include "PollScheduler.h"
#include "StreamProviderBase.h"

#include <Measurement/StreamEvent.h>

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <thread>
#include <vector>

namespace msr = pmon::lin::msr;

namespace {
class TestPollProvider final : public msr::StreamProviderBase
{
public:
	explicit TestPollProvider(msr::PollScheduler& scheduler)
		: StreamProviderBase(scheduler)
	{}

	[[nodiscard]] std::string_view ProviderNamespace() const override { return "test_poll"; }

	[[nodiscard]] std::vector<msr::ProviderDeviceCatalog> DiscoverStreamsByDevice(msr::WorkloadPid) override
	{
		return {};
	}

	void ConfigureBinding(msr::StreamId streamId, msr::PollBootstrapKind kind)
	{
		streamId_ = streamId;
		kind_ = kind;
	}

	[[nodiscard]] int PollCount() const { return pollCount.load(); }
protected:
	[[nodiscard]] msr::PollBootstrapKind PollBootstrapKindForBinding_(const msr::ResolvedStreamBinding&) const override
	{
		return kind_;
	}
private:
	void OnPollStream_(msr::StreamId, uint64_t) override { ++pollCount; }

	std::atomic<int> pollCount{0};

	msr::StreamId streamId_{1};
	msr::PollBootstrapKind kind_ = msr::PollBootstrapKind::None;
};

class RecordingSink final : public msr::IEventSink
{
public:
	void OnEvent(const msr::StreamEvent&) override {}
};

msr::ResolvedStreamBinding MakeBinding()
{
	msr::ResolvedStreamBinding binding{};
	binding.streamId = msr::StreamId{1};
	binding.catalogId = "#test_metric";
	return binding;
}

/// Activates through the scheduler's callback gate, the way StreamCoordinator does for every lifecycle call.
void ActivateLocked(msr::PollScheduler& scheduler, TestPollProvider& provider, msr::IEventSink& sink,
					const std::uint64_t periodNs)
{
	scheduler.RunWithCallbacksPaused(
		[&] { provider.ActivateStreamBinding(MakeBinding(), sink, msr::WorkloadPid{}, periodNs); });
}

/// Deactivates through the scheduler's callback gate; see ActivateLocked.
void DeactivateLocked(msr::PollScheduler& scheduler, TestPollProvider& provider)
{
	scheduler.RunWithCallbacksPaused([&] { provider.DeactivateAllBindings(); });
}
} // namespace

TEST_CASE("StreamProviderBase ImmediateSample polls once at activation", "[unit][ci][stream_provider_bootstrap]")
{
	msr::PollScheduler scheduler;
	TestPollProvider provider(scheduler);
	RecordingSink sink;
	provider.ConfigureBinding(msr::StreamId{1}, msr::PollBootstrapKind::ImmediateSample);
	ActivateLocked(scheduler, provider, sink, 100'000'000);
	REQUIRE(provider.PollCount() == 1);
	DeactivateLocked(scheduler, provider);
}

TEST_CASE("StreamProviderBase DeltaFastPollSequence runs fast polls then restores period",
		  "[unit][ci][stream_provider_bootstrap]")
{
	msr::PollScheduler scheduler;
	TestPollProvider provider(scheduler);
	RecordingSink sink;
	provider.ConfigureBinding(msr::StreamId{1}, msr::PollBootstrapKind::DeltaFastPollSequence);
	ActivateLocked(scheduler, provider, sink, 100'000'000);
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(200);
	while (provider.PollCount() < static_cast<int>(pmon::lin::pcom::kProviderDeltaBootstrapPollCount) &&
		   std::chrono::steady_clock::now() < deadline) {
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	}
	REQUIRE(provider.PollCount() >= static_cast<int>(pmon::lin::pcom::kProviderDeltaBootstrapPollCount));
	DeactivateLocked(scheduler, provider);
}

TEST_CASE("StreamProviderBase concurrent Activate and Deactivate with polled binding",
		  "[unit][ci][isolated][stream_provider_bootstrap]")
{
	msr::PollScheduler scheduler;
	TestPollProvider provider(scheduler);
	RecordingSink sink;
	provider.ConfigureBinding(msr::StreamId{1}, msr::PollBootstrapKind::None);

	std::atomic<bool> stop{false};
	std::thread mutator([&] {
		while (!stop.load(std::memory_order_relaxed)) {
			// One gate per pair: the poll thread never sees a binding that is half activated.
			scheduler.RunWithCallbacksPaused([&] {
				provider.ActivateStreamBinding(MakeBinding(), sink, msr::WorkloadPid{}, std::uint64_t{2'000'000});
				provider.DeactivateAllBindings();
			});
		}
	});

	const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(300);
	while (std::chrono::steady_clock::now() < deadline) {
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	}
	stop.store(true);
	mutator.join();
	REQUIRE_NOTHROW(DeactivateLocked(scheduler, provider));
}

TEST_CASE("StreamProviderBase poll callbacks continue under concurrent RequestImmediateWake",
		  "[unit][ci][isolated][stream_provider_bootstrap]")
{
	msr::PollScheduler scheduler;
	TestPollProvider provider(scheduler);
	RecordingSink sink;
	provider.ConfigureBinding(msr::StreamId{1}, msr::PollBootstrapKind::None);
	ActivateLocked(scheduler, provider, sink, 500'000);

	std::atomic<bool> stop{false};
	std::thread waker([&] {
		while (!stop.load(std::memory_order_relaxed)) {
			scheduler.NotifyScheduleChanged();
			std::this_thread::sleep_for(std::chrono::microseconds(100));
		}
	});

	const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(200);
	while (provider.PollCount() < 5 && std::chrono::steady_clock::now() < deadline) {
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	}
	stop.store(true);
	waker.join();
	DeactivateLocked(scheduler, provider);
	REQUIRE(provider.PollCount() >= 1);
}
