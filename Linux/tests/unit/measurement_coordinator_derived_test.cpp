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
#include <memory>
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

void SendPresentSample(const std::string& socketSpec, const double presentStartMs)
{
	const auto clientFd = vkp::ConnectAbstractVulkanEventSocket(socketSpec);
	REQUIRE(clientFd.has_value());
	const double presentEndMs = presentStartMs + (16.0 + 2.0 / 3.0);
	const vkp::VulkanCaptureIpcMessage message =
		vkp::MakeCaptureIpcPresentMessage(4242, 0, static_cast<uint64_t>(presentStartMs * 1e6),
										  static_cast<uint64_t>(presentEndMs * 1e6), 0, 0x1000, 0, 0);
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

	std::optional<double> observedFps;
	const auto fpsRow = pmon::lin::test::FindCatalogLeaf(*fixture.coordinator, "#present_instant_fps");
	REQUIRE(fpsRow.has_value());
	REQUIRE(fpsRow->entry.streamId.has_value());
	const msr::StreamId fpsId = *fpsRow->entry.streamId;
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
			observedFps = *scalar;
		}
	}};
	const std::vector<msr::StreamSubscribeRequest> subscribeRequests{
		{.catalogId = "#present_instant_fps", .logicalDeviceId = std::nullopt, .pollPeriodNs = std::nullopt}};
	fixture.coordinator->SubscribeToStreams(subscribeRequests, sink);

	std::thread client([&] {
		SendPresentSample(socketSpec, 0.0);
		SendPresentSample(socketSpec, 16.0 + 2.0 / 3.0);
	});

	for (int attempt = 0; attempt < 500 && !observedFps.has_value(); ++attempt) {
		std::this_thread::sleep_for(std::chrono::milliseconds(2));
	}
	client.join();

	REQUIRE(observedFps.has_value());
	REQUIRE_THAT(*observedFps, Catch::Matchers::WithinAbs(60.0, 0.5));
}
