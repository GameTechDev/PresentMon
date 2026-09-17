// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include "CallbackEventSink.h"
#include "IStreamProvider.h"
#include "MeasurementInternalIds.h"
#include "Measurement/StreamEvent.h"
#include "StreamProviderBase.h"
#include <Measurement/StreamCatalog.h>
#include <Measurement/StreamCoordinator.h>
#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace msr = pmon::lin::msr;

namespace {
class WorkloadScopeStub final : public msr::StreamProviderBase
{
public:
	[[nodiscard]] std::string_view ProviderNamespace() const override { return "stub_scope"; }

	[[nodiscard]] std::vector<msr::ProviderDeviceCatalog> DiscoverStreamsByDevice(msr::WorkloadPid) override
	{
		msr::ProviderDeviceCatalog device{};
		device.streams = {{.catalogId = "#process_rss_bytes",
						   .priority = 10,
						   .streamBinding = msr::StreamBindingRequirement::WorkloadPid,
						   .inputCatalogIds = {},
						   .available = true}};
		return {device};
	}

	[[nodiscard]] msr::WorkloadPid LastActivateWorkloadPid() const { return BoundWorkloadPid(); }
private:
	void OnPollStream_(msr::StreamId, uint64_t) override {}
};
} // namespace

TEST_CASE("StreamCoordinator activates workload-scoped streams without presenter pid", "[unit][ci][measurement]")
{
	std::vector<std::unique_ptr<msr::IStreamProvider>> providers;
	auto stub = std::make_unique<WorkloadScopeStub>();
	auto* stubPtr = stub.get();
	providers.push_back(std::move(stub));

	const auto coordinator = std::make_unique<msr::StreamCoordinator>(std::move(providers));

	msr::CallbackEventSink sink{[](msr::StreamEvent) {}};
	const std::vector<msr::StreamSubscribeRequest> subscribeRequests{
		{.catalogId = "#process_rss_bytes", .logicalDeviceId = std::nullopt, .pollPeriodNs = std::nullopt}};
	coordinator->SubscribeToStreams(subscribeRequests, sink);
	REQUIRE(stubPtr->LastActivateWorkloadPid().value == -1);
}
