// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "CallbackEventSink.h"
#include "MeasurementIpcTestHelpers.h"
#include <Measurement/StreamCoordinator.h>
#include "Measurement/StreamEvent.h"
#include <VulkanLayerHost/VulkanCaptureIpc.h>
#include <VulkanLayerHost/VulkanEventTransport.h>
#include "catch2/matchers/catch_matchers.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <cstdint>
#include <string>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <type_traits>
#include <variant>
#include <vector>

namespace msr = pmon::lin::msr;
namespace vkp = pmon::lin::vkp;

namespace {
void SendTargetActivation(const std::string& socketSpec, const int workloadPid)
{
	const auto clientFd = vkp::ConnectAbstractVulkanEventSocket(socketSpec);
	REQUIRE(clientFd.has_value());
	const vkp::VulkanCaptureIpcMessage activation =
		vkp::MakeCaptureIpcTargetActivationMessage(static_cast<uint32_t>(workloadPid), 0);
	REQUIRE(send(*clientFd, &activation, sizeof(activation), MSG_NOSIGNAL) == static_cast<ssize_t>(sizeof(activation)));
	close(*clientFd);
}

void SendPresentSample(const std::string& socketSpec, const double presentStartMs,
					   const std::uint64_t swapchainHandle = 0x1000)
{
	const auto clientFd = vkp::ConnectAbstractVulkanEventSocket(socketSpec);
	REQUIRE(clientFd.has_value());
	const double presentEndMs = presentStartMs + (16.0 + 2.0 / 3.0);
	const vkp::VulkanCaptureIpcMessage message =
		vkp::MakeCaptureIpcPresentMessage(4242, 0, static_cast<uint64_t>(presentStartMs * 1e6),
										  static_cast<uint64_t>(presentEndMs * 1e6), 0, swapchainHandle, 0, 0);
	REQUIRE(send(*clientFd, &message, sizeof(message), MSG_NOSIGNAL) == static_cast<ssize_t>(sizeof(message)));
	close(*clientFd);
}
} // namespace

TEST_CASE("StreamCoordinator routes consecutive present starts through DerivedCore instant fps", "[unit][measurement]")
{
	pmon::lin::test::CoreCoordinatorFixture fixture;
	const std::string socketSpec(fixture.PresenterSocketSpec());
	REQUIRE_FALSE(socketSpec.empty());
	SendTargetActivation(socketSpec, 4242);
	pmon::lin::test::WaitForRegistryResolved(*fixture.coordinator);

	std::mutex observedMutex;
	std::condition_variable observedCv;
	std::optional<double> observedFps;
	const auto fpsRow = pmon::lin::test::FindCatalogLeaf(*fixture.coordinator, "#present_instant_fps");
	REQUIRE(fpsRow.has_value());
	REQUIRE(fpsRow->entry.streamId.has_value());
	const msr::StreamId fpsId = *fpsRow->entry.streamId;
	const auto fpsDescriptor = fixture.coordinator->DescribeStream(fpsId);
	REQUIRE(fpsDescriptor.has_value());
	REQUIRE(fpsDescriptor->aggregationBinding.participation == msr::StreamAggregationParticipation::Frame);
	REQUIRE(fpsDescriptor->aggregationBinding.frameEssentiality == msr::FrameStreamEssentiality::Optional);
	msr::CallbackEventSink sink{[&](const msr::StreamEvent event) {
		if (event.streamId != fpsId) {
			return;
		}
		const std::optional<double> scalar = std::visit(
			[](const auto& v) -> std::optional<double> {
				using T = std::decay_t<decltype(v)>;
				if constexpr (std::is_same_v<T, double>) {
					return v;
				}
				if constexpr (std::is_integral_v<T>) {
					return static_cast<double>(v);
				}
				return std::nullopt;
			},
			event.value);
		if (scalar) {
			{
				const std::lock_guard lock(observedMutex);
				observedFps = *scalar;
			}
			observedCv.notify_one();
		}
	}};
	const std::vector<msr::StreamSubscribeRequest> subscribeRequests{
		{.catalogId = "#present_instant_fps", .logicalDeviceId = std::nullopt, .pollPeriodNs = std::nullopt}};
	fixture.coordinator->SubscribeToStreams(subscribeRequests, sink);

	std::thread client([&] {
		SendPresentSample(socketSpec, 0.0);
		SendPresentSample(socketSpec, 16.0 + 2.0 / 3.0);
	});

	bool receivedFps = false;
	{
		std::unique_lock lock(observedMutex);
		receivedFps = observedCv.wait_for(lock, std::chrono::seconds(1), [&] { return observedFps.has_value(); });
	}
	client.join();

	REQUIRE(receivedFps);
	std::optional<double> fps;
	{
		const std::lock_guard lock(observedMutex);
		fps = observedFps;
	}
	REQUIRE(fps.has_value());
	REQUIRE_THAT(*fps, Catch::Matchers::WithinAbs(60.0, 0.5));
}

TEST_CASE("DerivedCore tracks between-presents per swap chain independently", "[unit][measurement]")
{
	pmon::lin::test::CoreCoordinatorFixture fixture;
	const std::string socketSpec(fixture.PresenterSocketSpec());
	REQUIRE_FALSE(socketSpec.empty());
	SendTargetActivation(socketSpec, 4242);
	pmon::lin::test::WaitForRegistryResolved(*fixture.coordinator);

	std::mutex observedMutex;
	std::condition_variable observedCv;
	std::vector<double> observedIntervals;
	const auto intervalRow = pmon::lin::test::FindCatalogLeaf(*fixture.coordinator, "#presented_frame_time");
	REQUIRE(intervalRow.has_value());
	REQUIRE(intervalRow->entry.streamId.has_value());
	const msr::StreamId intervalId = *intervalRow->entry.streamId;
	const auto intervalDescriptor = fixture.coordinator->DescribeStream(intervalId);
	REQUIRE(intervalDescriptor.has_value());
	REQUIRE(intervalDescriptor->aggregationBinding.participation == msr::StreamAggregationParticipation::Frame);
	REQUIRE(intervalDescriptor->aggregationBinding.frameEssentiality == msr::FrameStreamEssentiality::Optional);
	msr::CallbackEventSink sink{[&](const msr::StreamEvent event) {
		if (event.streamId != intervalId) {
			return;
		}
		if (const std::optional<double> scalar = msr::StreamPayloadAsDouble(event.value)) {
			{
				const std::lock_guard lock(observedMutex);
				observedIntervals.push_back(*scalar);
			}
			observedCv.notify_one();
		}
	}};
	const std::vector<msr::StreamSubscribeRequest> subscribeRequests{
		{.catalogId = "#presented_frame_time", .logicalDeviceId = std::nullopt, .pollPeriodNs = std::nullopt}};
	fixture.coordinator->SubscribeToStreams(subscribeRequests, sink);

	std::thread client([&] {
		// Interleave two swap chains so a global last-present would invent a wrong first interval on chain B.
		SendPresentSample(socketSpec, 0.0, 0x1000);
		SendPresentSample(socketSpec, 5.0, 0x2000);
		SendPresentSample(socketSpec, 16.0 + 2.0 / 3.0, 0x1000);
		SendPresentSample(socketSpec, 25.0, 0x2000);
	});

	bool receivedIntervals = false;
	{
		std::unique_lock lock(observedMutex);
		receivedIntervals =
			observedCv.wait_for(lock, std::chrono::seconds(1), [&] { return observedIntervals.size() >= 2; });
	}
	client.join();

	REQUIRE(receivedIntervals);
	std::vector<double> intervals;
	{
		const std::lock_guard lock(observedMutex);
		intervals = observedIntervals;
	}
	REQUIRE(intervals.size() == 2);
	REQUIRE_THAT(intervals[0], Catch::Matchers::WithinAbs(16.0 + 2.0 / 3.0, 0.05));
	REQUIRE_THAT(intervals[1], Catch::Matchers::WithinAbs(20.0, 0.05));
}
