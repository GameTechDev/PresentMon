// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "CallbackEventSink.h"
#include "Measurement/StreamEvent.h"
#include <VulkanLayerHost/VulkanCaptureIpc.h>
#include <VulkanLayerHost/VulkanEventTransport.h>
#include "MeasurementIpcTestHelpers.h"
#include <Measurement/StreamCoordinator.h>
#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <sys/socket.h>
#include <sys/types.h>
#include <thread>
#include <unistd.h>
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
} // namespace

TEST_CASE("StreamCoordinator dispatches Poll via PollScheduler subscriptions", "[unit][measurement]")
{
	pmon::lin::test::CoreCoordinatorFixture fixture;
	const std::string socketSpec(fixture.PresenterSocketSpec());
	REQUIRE_FALSE(socketSpec.empty());
	SendTargetActivation(socketSpec, 4242);
	pmon::lin::test::WaitForRegistryResolved(*fixture.coordinator);
	const auto cpuRow = pmon::lin::test::FindCatalogLeaf(*fixture.coordinator, "#cpu_util_percent");
	REQUIRE(cpuRow.has_value());
	REQUIRE_FALSE(cpuRow->logicalDeviceId.has_value());

	std::size_t sampleCount = 0;
	REQUIRE(cpuRow->entry.streamId.has_value());
	const msr::StreamId cpuId = *cpuRow->entry.streamId;
	msr::CallbackEventSink sink{[&](const msr::StreamEvent event) {
		if (event.streamId == cpuId) {
			++sampleCount;
		}
	}};
	const std::vector<msr::StreamSubscribeRequest> subscribeRequests{
		{.catalogId = cpuRow->entry.catalogId, .logicalDeviceId = std::nullopt, .pollPeriodNs = 10'000'000ULL}};
	fixture.coordinator->SubscribeToStreams(subscribeRequests, sink);
	std::this_thread::sleep_for(std::chrono::milliseconds(150));
	REQUIRE(sampleCount > 0);
}
